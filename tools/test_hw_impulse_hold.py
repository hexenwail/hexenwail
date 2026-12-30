#!/usr/bin/env python3
"""HexenWorld holds an impulse until a move packet carries it (GitHub #570).

CL_SendCmd samples in_impulse through CL_GetImpulse, which clears it, and
hands it to HWCL_SendCmd.  HWCL_SendCmd returned early when the netchan was
choked (HWNetchan_CanPacket false), so an `impulse N` sampled on a choked
tick never went out and the next tick's command carried 0.  The client
netchan chokes at its fixed 2500 bytes/s, and HWCL_Frame spends some of that
on an empty packet every rendered frame, so a single `impulse` from a cfg
or a bind could do nothing until repeated.

HWCL_SendCmd now keeps a sampled impulse in hwcl_held_impulse and clears it
only once a packet carrying it has left (HWNetchan_Transmit returned true).
This compiles the real HWCL_SendCmd out of cl_hw.c, with the real
cl_hw_predict.inc for the command ring, against a stub netchan that records
the three usercmds of every packet, and checks:

  * an impulse sampled on a choked tick goes out on the first packet that
    leaves, in the current command, once; the ticks after carry 0;
  * the ring records it once, under the sequence it left with, and a choked
    tick records nothing and marks the ring choked;
  * a packet the netchan refuses (overflow: nothing sent, sequence not
    advanced) keeps it held;
  * a packet whose reliable part crowds the move out (sequence advanced,
    HWNetchan_Transmit false, GitHub #652) keeps it held and records nothing;
  * a tick sampling 0 does not clear a held impulse; a newer impulse
    replaces it (two in one frame always did that);
  * an unchoked impulse goes out on its own tick and is not sent twice;
  * the two backup commands never carry an impulse;
  * an impulse sampled while not connected is dropped, not held for the
    next session;

and pins the wiring (source checks): the declaration, the reset with the
ring in HWCL_Disconnect, HWCL_Changing and HWCL_ParseServerData, and
CL_SendCmd sampling the impulse once and passing it to HWCL_SendCmd.

Every run also applies a list of mutations to cl_hw.c in memory and requires
each to be caught, plus a control that must still pass, so a check that has
gone blind fails here.  The first mutation is the pre-#570 code.

Needs python3, rustc and a C compiler; compatibility.yml.

  python3 tools/test_hw_impulse_hold.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

from hw_prediction_fixture import prediction_lib

ROOT = Path(__file__).resolve().parents[1]
CLHW = ROOT / "engine/hexen2/cl_hw.c"
CLMAIN = ROOT / "engine/rust/src/cl_input.rs"
INC = ROOT / "engine/hexen2/cl_hw_predict.inc"
PRED = ROOT / "engine/rust/src/cl_predict_hw.rs"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef unsigned char byte;
typedef float vec_t;
typedef vec_t vec3_t[3];
#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorLength(a)		sqrt ((a)[0] * (a)[0] + (a)[1] * (a)[1] + (a)[2] * (a)[2])
'''

# What HWCL_SendCmd reaches outside itself, stubbed.  The netchan records the
# usercmds HWCL_WriteUsercmd wrote for each packet that leaves.
STUBS = r'''
typedef struct { vec3_t viewangles; float forwardmove, sidemove, upmove; byte lightlevel; } usercmd_t;
typedef struct { byte *data; int maxsize; int cursize; } sizebuf_t;
typedef struct { int outgoing_sequence; } stub_netchan_t;
enum { hwcl_disconnected, hwcl_connecting, hwcl_connected };
#define HW_CLC_MOVE 3

static struct { vec3_t viewangles; } cl;
static double host_frametime = 1.0 / 72;
static int hwcl_state = hwcl_connected;
static int hwcl_protocol = 1;
static stub_netchan_t hwcl_netchan;
static hwcl_predict_t hwcl_pred;
static hwcl_move_history_t hwcl_cmd_history;
static int hwcl_held_impulse;
static int hwcl_held_buttons;

static int can_packet = 1;	/* HWNetchan_CanPacket */
static int refuse = 0;		/* HWNetchan_Transmit refuses (overflow) */
static int crowd = 0;		/* the reliable part crowds the move out */
#define MAXPK 64
static int pending[3], npending;
static int pk_impulse[MAXPK][3], pk_seq[MAXPK], npk;

static qboolean HWNetchan_CanPacket (const stub_netchan_t *c) { (void)c; return can_packet; }
static void SZ_Init (sizebuf_t *b, byte *d, int n) { b->data = d; b->maxsize = n; b->cursize = 0; }
static void MSG_WriteByte (sizebuf_t *b, int v) { if (b->cursize < b->maxsize) b->data[b->cursize++] = (byte)v; }
static void HWCL_WriteUsercmd (sizebuf_t *b, const hwcl_usercmd_t *cmd, qboolean last)
{
	(void)b; (void)last;
	/* the increment inside the test: GCC 16's -Warray-bounds takes an
	 * unbounded npending++ to wrap to INT_MIN and fails the -Werror build */
	if (npending < 3)
		pending[npending++] = cmd->impulse;
}
/* As net_chan.c: overflow sends nothing and leaves the sequence; a reliable
 * part that leaves no room spends the sequence without the move. */
static qboolean HWNetchan_Transmit (stub_netchan_t *c, int len, byte *data)
{
	int i;

	(void)len; (void)data;
	npending = 0;
	if (refuse)
		return false;
	if (crowd)
	{
		c->outgoing_sequence++;
		return false;
	}
	if (npk < MAXPK)
	{
		for (i = 0; i < 3; i++)
			pk_impulse[npk][i] = pending[i];
		pk_seq[npk] = c->outgoing_sequence;
		npk++;
	}
	c->outgoing_sequence++;
	return true;
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

static void reset (void)
{
	hwcl_state = hwcl_connected;
	hwcl_netchan.outgoing_sequence = 1;
	HWCL_PredReset (&hwcl_pred);
	hwcl_cmd_history.ready = false;
	hwcl_held_impulse = 0;
	can_packet = 1;
	refuse = 0;
	crowd = 0;
	npending = 0;
	npk = 0;
}

static void tick (int impulse)
{
	usercmd_t c;

	memset (&c, 0, sizeof(c));
	c.forwardmove = 200;
	HWCL_SendCmd (&c, 0, 0, impulse);
}

/* What the server runs from the packets that left, none lost: the current
 * command of each.  Returns how many carried impulse imp. */
static int server_saw (int imp)
{
	int i, n = 0;

	for (i = 0; i < npk; i++)
		if (pk_impulse[i][2] == imp)
			n++;
	return n;
}

static int backups_clean (void)
{
	int i;

	for (i = 0; i < npk; i++)
		if (pk_impulse[i][0] || pk_impulse[i][1])
			return 0;
	return 1;
}

static int ring_impulses (int imp, int *seq)
{
	int age, n = 0;

	for (age = 0; age < hwcl_pred.count; age++)
	{
		const hwcl_pred_cmd_t *c = &hwcl_pred.ring[age];
		if (c->cmd.impulse == imp)
		{
			n++;
			*seq = c->sequence;
		}
	}
	return n;
}

int main (void)
{
	int seq = -1;
	int i;

	/* A: choked on the impulse's tick and two more, then the channel opens. */
	reset ();
	tick (0);
	can_packet = 0;
	tick (10);
	CHECK (hwcl_pred.choked, "a choked tick marks the ring choked");
	tick (0);
	tick (0);
	CHECK (npk == 1 && hwcl_pred.count == 1, "choked ticks send and record nothing (%d packets, %d in ring)", npk, hwcl_pred.count);
	can_packet = 1;
	tick (0);
	CHECK (!hwcl_pred.choked, "a sent command clears the choke");
	tick (0);
	tick (0);
	CHECK (npk == 4, "three packets after the choke (%d)", npk - 1);
	CHECK (server_saw (10) == 1, "an impulse sampled on a choked tick reaches the server once (%d)", server_saw (10));
	CHECK (npk >= 2 && pk_impulse[1][2] == 10, "it leaves on the first packet after the choke (%d)", npk >= 2 ? pk_impulse[1][2] : -1);
	CHECK (npk >= 4 && pk_impulse[2][2] == 0 && pk_impulse[3][2] == 0, "the packets after it carry 0");
	CHECK (ring_impulses (10, &seq) == 1 && npk >= 2 && seq == pk_seq[1],
		"the ring records it once, under the sequence it left with (%d, seq %d)", ring_impulses (10, &seq), seq);
	CHECK (backups_clean (), "no backup command carries an impulse");

	/* B: the netchan refuses the packet (overflow): nothing left, still held. */
	reset ();
	tick (0);
	refuse = 1;
	tick (11);
	CHECK (npk == 1 && hwcl_pred.count == 1, "a refused packet records nothing");
	refuse = 0;
	tick (0);
	tick (0);
	CHECK (server_saw (11) == 1 && pk_impulse[1][2] == 11, "an impulse in a refused packet goes on the next one, once (%d)", server_saw (11));
	CHECK (ring_impulses (11, &seq) == 1, "and is recorded once");
	CHECK (backups_clean (), "no backup command carries an impulse (refused)");

	/* B2: the reliable part crowds the move out: the sequence is spent, the
	 * move never left, so nothing is recorded and the impulse stays held. */
	reset ();
	tick (0);
	crowd = 1;
	tick (17);
	CHECK (npk == 1 && hwcl_pred.count == 1, "a crowded-out move records nothing (%d packets, %d in ring)", npk, hwcl_pred.count);
	CHECK (hwcl_pred.choked, "a crowded-out move marks the ring choked");
	crowd = 0;
	tick (0);
	tick (0);
	CHECK (server_saw (17) == 1 && pk_impulse[1][2] == 17, "an impulse crowded out goes on the next packet, once (%d)", server_saw (17));
	CHECK (ring_impulses (17, &seq) == 1 && seq == pk_seq[1], "and is recorded once, under the sequence it left with (seq %d)", seq);

	/* C: a newer impulse during the choke replaces the held one. */
	reset ();
	can_packet = 0;
	tick (12);
	tick (13);
	tick (0);
	can_packet = 1;
	tick (0);
	tick (0);
	CHECK (server_saw (13) == 1 && server_saw (12) == 0, "the newest impulse wins and goes once (12: %d, 13: %d)", server_saw (12), server_saw (13));

	/* D: unchoked: on its own tick, never twice. */
	reset ();
	tick (0);
	tick (14);
	for (i = 0; i < 5; i++)
		tick (0);
	CHECK (npk == 7 && pk_impulse[1][2] == 14, "an unchoked impulse goes on its own tick");
	CHECK (server_saw (14) == 1, "and only once (%d)", server_saw (14));
	CHECK (ring_impulses (14, &seq) == 1, "and is recorded once (ring)");
	CHECK (backups_clean (), "no backup command carries an impulse (unchoked)");

	/* E: sampled while not connected: dropped, not carried into the session. */
	reset ();
	hwcl_state = hwcl_connecting;
	tick (15);
	hwcl_state = hwcl_connected;
	tick (0);
	tick (0);
	CHECK (server_saw (15) == 0, "an impulse from before the connection is not sent (%d)", server_saw (15));

	/* F: a long choke, impulse every few ticks, then open: one per packet,
	 * never repeated, the last one standing. */
	reset ();
	can_packet = 0;
	for (i = 0; i < 20; i++)
		tick (i == 3 ? 16 : 0);
	can_packet = 1;
	for (i = 0; i < 4; i++)
		tick (0);
	CHECK (server_saw (16) == 1, "a 20-tick choke still delivers the impulse once (%d)", server_saw (16));

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def usercmd_typedef(src):
    m = re.search(r"^typedef struct\n\{\n\tvec3_t angles;\n.*?^\} hwcl_usercmd_t;", src, re.S | re.M)
    if not m:
        raise ValueError("hwcl_usercmd_t typedef not found in cl_hw.c")
    return m.group(0) + "\n"


def source_checks(clhw, clmain):
    errs = []
    if "\nstatic int hwcl_held_impulse;\n" not in clhw:
        errs.append("cl_hw.c must declare static int hwcl_held_impulse")
    try:
        for fn in ("HWCL_Disconnect", "HWCL_Changing", "HWCL_ParseServerData"):
            body = function_body(clhw, fn)
            if not re.search(r"HWCL_PredReset \(&hwcl_pred\);\n\thwcl_held_impulse = 0;\n", body):
                errs.append("%s must drop the held impulse with the ring" % fn)
        send = clmain.partition('fn CL_SendCmd()')[2]
        if send.count("CL_GetImpulse()") != 1 or "let impulse = unsafe { CL_GetImpulse() };" not in send:
            errs.append("CL_SendCmd must sample the impulse exactly once")
        if "Host_TryHWMove(cmd, buttons, edges, impulse)" not in send:
            errs.append("CL_SendCmd must hand the sampled impulse to HWCL_SendCmd")
    except ValueError as e:
        errs.append(str(e))
    return errs


def run_fixture(cc, clhw, inc, td, mutant):
    """Returns None on pass, else the failure text."""
    try:
        src = PRELUDE + usercmd_typedef(clhw) + inc + STUBS + function_body(clhw, "HWCL_SendCmd") + HARNESS
    except ValueError as e:
        return str(e)
    c = Path(td) / "h.c"
    exe = Path(td) / "h"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-o", str(exe), str(c), *prediction_lib(td, mutant), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:]
    return None


def check(cc, clhw, clmain, inc, td, mutant=None):
    errs = source_checks(clhw, clmain)
    if errs:
        return "\n".join(errs)
    return run_fixture(cc, clhw, inc, td, mutant)


HOLD = "\tif (impulse)\n\t\thwcl_held_impulse = impulse;\n"
CHOKE = "\tif (!HWNetchan_CanPacket (&hwcl_netchan))\n\t{\n\t\tHWCL_PredChoke (&hwcl_pred);\n\t\treturn;\n\t}\n"
CLEAR = "\t\tHWCL_PredRecord (&hwcl_pred, sequence, &sent);\n\t\thwcl_held_impulse = 0;\n"

# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("pre-#570: the sampled impulse goes straight into the command", "clhw",
     "buttons | hwcl_held_buttons, hwcl_held_impulse,", "buttons | hwcl_held_buttons, impulse,", 1),
    ("the choke drops the held impulse", "clhw",
     "\t\tHWCL_PredChoke (&hwcl_pred);\n\t\treturn;\n",
     "\t\tHWCL_PredChoke (&hwcl_pred);\n\t\thwcl_held_impulse = 0;\n\t\treturn;\n", 1),
    ("cleared even when the netchan refused the packet", "clhw",
     "\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n}",
     "\telse\n\t{\n\t\tHWCL_PredChoke (&hwcl_pred);\n\t\thwcl_held_impulse = 0;\n\t}\n}", 1),
    ("cleared when the sequence moved, though the move was crowded out (#652)", "clhw",
     "\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n}",
     "\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n\tif (hwcl_netchan.outgoing_sequence != sequence)\n\t\thwcl_held_impulse = 0;\n}", 1),
    ("never cleared after a send", "clhw",
     CLEAR, "\t\tHWCL_PredRecord (&hwcl_pred, sequence, &sent);\n", 1),
    ("a tick sampling 0 overwrites the held impulse", "clhw",
     HOLD, "\thwcl_held_impulse = impulse;\n", 1),
    ("held while not connected", "clhw",
     "\tif (hwcl_state != hwcl_connected || hwcl_protocol == 0)\n\t\treturn;\n" + "\t/*",
     HOLD + "\tif (hwcl_state != hwcl_connected || hwcl_protocol == 0)\n\t\treturn;\n" + "\t/*", 1),
    ("the backup command keeps the impulse", "pred",
     "Command { impulse: 0, ..*current }", "*current", 1),
    ("HWCL_Disconnect keeps the held impulse", "clhw",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_impulse = 0;\n\thwcl_held_buttons = 0;\n\thwcl_local =",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_buttons = 0;\n\thwcl_local =", 1),
    ("HWCL_Changing keeps the held impulse", "clhw",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_impulse = 0;\n\thwcl_held_buttons = 0;\n\tcls.state = ca_connected;",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_buttons = 0;\n\tcls.state = ca_connected;", 1),
    ("HWCL_ParseServerData keeps the held impulse", "clhw",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_impulse = 0;\n\thwcl_held_buttons = 0;\n\thwcl_model_count = 1;",
     "\tHWCL_PredReset (&hwcl_pred);\n\thwcl_held_buttons = 0;\n\thwcl_model_count = 1;", 1),
    ("CL_SendCmd samples the impulse twice", "clmain",
     "Host_TryHWMove(cmd, buttons, edges, impulse)", "Host_TryHWMove(cmd, buttons, edges, CL_GetImpulse())", 1),
]

CONTROLS = [
    ("a comment in HWCL_SendCmd", "clhw", CHOKE, "\t/* control */\n" + CHOKE, 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {"clhw": CLHW.read_text(), "clmain": CLMAIN.read_text(), "pred": PRED.read_text()}
    inc = INC.read_text()
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs["clhw"], srcs["clmain"], inc, td)
        if err:
            sys.exit("FAIL: HexenWorld impulse hold (#570):\n" + err)
        if args.no_mutants:
            return
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            mutant = m["pred"] if which == "pred" else None
            if check(cc, m["clhw"], m["clmain"], inc, td, mutant) is None:
                blind.append(name)
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m["clhw"], m["clmain"], inc, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS HexenWorld holds an impulse until a packet carries it (#570): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
