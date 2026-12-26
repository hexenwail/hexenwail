#!/usr/bin/env python3
"""A move the netchan drops is not recorded as sent (GitHub #652, item 3).

HWNetchan_Transmit writes the reliable part of a packet first and the
unreliable part only if it still fits.  When a large reliable message leaves
no room, the move is dropped but the packet still goes out under a new
outgoing sequence, and the caller could not tell: HWCL_SendCmd recorded the
command in the prediction ring whenever the sequence advanced.  The server
never runs that command, yet an ack of that sequence told the ring it had.

Transmit now returns whether the unreliable part went out (the Rust module,
its C reference net_chan.c, net.h and hwsv's forwarding shim alike; hwsv
ignores it), and HWCL_SendCmd records the move only then, marking the tick
choked otherwise.  The wire format is unchanged.

This compiles the real HWCL_SendCmd out of cl_hw.c, with the real
cl_hw_predict.inc, against a stub netchan that can crowd a move out (sequence
advanced, false returned) or choke, and checks:

  * a crowded-out move is not in the ring and the tick is marked choked; the
    moves around it are recorded under the sequences they left with, so an
    ack of the crowded packet names the move before it;
  * a choked tick records nothing and sends nothing;

and pins the contract on the netchan side: Transmit returns the "unreliable
part fitted" test in the Rust module and in net_chan.c, false on overflow,
declared qboolean in net.h and forwarded by net_chan_target.c, and the
differential harness runs the crowded case (scripts/check-rust-net-chan.sh
runs that harness, which checks the C and Rust return values against each
other and against the expected ones).

Every run also applies a list of mutations to the sources in memory and
requires each to be caught (the first is the pre-fix HWCL_SendCmd), so a
check that has gone blind fails here. Needs python3, rustc and a C compiler;
compatibility.yml.

  python3 tools/test_hw_transmit_payload.py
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
CLHW = "engine/hexen2/cl_hw.c"
INC = "engine/hexen2/cl_hw_predict.inc"
RS = "engine/rust/src/net_chan.rs"
NETCHAN_C = "engine/hexenworld/shared/net_chan.c"
NET_H = "engine/hexenworld/shared/net.h"
SHIM = "engine/rust/net_chan_target.c"
HARNESS_C = "engine/rust/net_chan/tests/diff_harness.c"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
typedef float vec_t;
typedef vec_t vec3_t[3];
#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorLength(a)		sqrt ((a)[0] * (a)[0] + (a)[1] * (a)[1] + (a)[2] * (a)[2])
'''

STUBS = r'''
typedef struct { float forwardmove, sidemove, upmove; int lightlevel; } usercmd_t;
typedef struct { byte *data; int maxsize, cursize; } sizebuf_t;
static void SZ_Init (sizebuf_t *b, byte *d, int n) { b->data = d; b->maxsize = n; b->cursize = 0; }
static void MSG_WriteByte (sizebuf_t *b, int c) { if (b->cursize < b->maxsize) b->data[b->cursize++] = (byte)c; }
static void HWCL_WriteUsercmd (sizebuf_t *b, const hwcl_usercmd_t *c, qboolean full)
{ (void) full; MSG_WriteByte (b, c->forwardmove & 255); }
#define HW_CLC_MOVE 3
enum { hwcl_disconnected, hwcl_connecting, hwcl_connected };
static int hwcl_state = hwcl_connected, hwcl_protocol = 26;
static struct { vec3_t viewangles; } cl;
static double host_frametime = 1.0 / 72;
static qboolean hwcl_have_cmd_history;
static hwcl_usercmd_t hwcl_cmd_history[3];
static hwcl_predict_t hwcl_pred;
static int hwcl_held_impulse, hwcl_held_buttons;

/* the netchan: per tick, 'o' sends, 'x' crowds the move out, 'c' chokes */
typedef struct { int outgoing_sequence; } netchan_t;
static netchan_t hwcl_netchan;
static char mode = 'o';
static int packets, moves_on_wire[64];
static qboolean HWNetchan_CanPacket (const netchan_t *c) { (void) c; return mode != 'c'; }
static qboolean HWNetchan_Transmit (netchan_t *c, int length, byte *data)
{
	(void) length;
	moves_on_wire[c->outgoing_sequence & 63] = mode == 'o' ? data[3] : -1;	/* clc, oldest, oldcmd, current */
	c->outgoing_sequence++;
	packets++;
	return mode == 'o';
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL: "); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

int main (void)
{
	static const char ticks[] = "ooxoocoo";
	usercmd_t u;
	int i, ring_moves = 0, choked_after_x = 0;

	HWCL_PredReset (&hwcl_pred);
	hwcl_netchan.outgoing_sequence = 10;
	memset (&u, 0, sizeof(u));
	for (i = 0; ticks[i]; i++)
	{
		mode = ticks[i];
		u.forwardmove = (float)(4 * (i + 1));	/* the move's id, as the server decodes it */
		HWCL_SendCmd (&u, 0, 0, 0);
		if (mode != 'o')
			choked_after_x += hwcl_pred.choked;
	}

	CHECK (packets == 7, "7 of 8 ticks should put a packet on the wire (%d)", packets);
	CHECK (choked_after_x == 2, "the crowded-out and the choked ticks should both mark the ring choked (%d)", choked_after_x);
	for (i = 0; i < hwcl_pred.count; i++)
	{
		hwcl_pred_cmd_t *c = &hwcl_pred.ring[i];
		int on_wire = moves_on_wire[c->sequence & 63];

		ring_moves++;
		CHECK (on_wire == c->cmd.forwardmove,
			"ring: the move under sequence %d is %d, but that packet carried %d",
			c->sequence, c->cmd.forwardmove, on_wire);
	}
	CHECK (ring_moves == 6, "6 moves left; the ring holds %d", ring_moves);
	/* sequences 10 11 12(crowded) 13 14 (choke sends none) 15 16 */
	{
		hwcl_pred_replay_t replay;
		hwcl_pred_flags_t flags = {0};
		vec3_t zero = {0};
		HWCL_PredAck (&hwcl_pred, 12, zero, zero, &flags, 0, 0, 64);
		CHECK (HWCL_PredBegin (&hwcl_pred, &replay) == 4 &&
				HWCL_PredResume (&hwcl_pred, &replay) && replay.cmd.forwardmove == 16,
			"acking crowded packet 12 must settle 11 and replay 13 first");
	}
	if (failures)
		return 1;
	printf ("8 ticks: %d packets, %d moves in the ring, crowded and choked ticks marked\nok\n", packets, ring_moves);
	return 0;
}
'''


def load():
    return {p: (ROOT / p).read_text() for p in (CLHW, INC, RS, NETCHAN_C, NET_H, SHIM, HARNESS_C)}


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


def source_checks(src):
    errs = []
    rs = src[RS]
    start = rs.find('pub unsafe extern "C" fn HWNetchan_Transmit(')
    sig_end = rs.find(" {\n", start)
    if start < 0 or sig_end < 0 or not rs[start:sig_end].endswith(") -> c_int"):
        errs.append("net_chan.rs: HWNetchan_Transmit must return c_int")
    else:
        body = rs[sig_end:rs.index("\n    }\n", sig_end)]
        if "let sent_unreliable = senddata.maxsize - senddata.cursize >= length;\n        if sent_unreliable {" not in body:
            errs.append("net_chan.rs: Transmit must write the unreliable part exactly when it reports it")
        if not body.rstrip().endswith("sent_unreliable as c_int"):
            errs.append("net_chan.rs: Transmit must return whether the unreliable part went out")
        if "            return 0;\n        }" not in body:
            errs.append("net_chan.rs: Transmit must return 0 when the channel has overflowed")
    try:
        c = function_body(src[NETCHAN_C], "Netchan_Transmit")
    except ValueError as e:
        return errs + [str(e)]
    if not c.startswith("qboolean Netchan_Transmit"):
        errs.append("net_chan.c: Netchan_Transmit must return qboolean")
    if "\tsent_unreliable = (senddata.maxsize - senddata.cursize >= length);\n\tif (sent_unreliable)\n" not in c \
            or "\treturn sent_unreliable;\n}" not in c or "\t\treturn false;\n\t}" not in c:
        errs.append("net_chan.c: the C reference must return what the port returns")
    if "qboolean Netchan_Transmit (netchan_t *chan, int length, byte *data);" not in src[NET_H]:
        errs.append("net.h: Netchan_Transmit must be declared qboolean")
    if "extern qboolean HWNetchan_Transmit (netchan_t *chan, int length, byte *data);" not in src[SHIM] or \
            "\treturn HWNetchan_Transmit (chan, length, data);" not in src[SHIM]:
        errs.append("net_chan_target.c: hwsv's Netchan_Transmit must forward the result")
    h = src[HARNESS_C]
    if 'run_case("reliable crowds out the unreliable", scenario_crowded);' not in h or \
            "qboolean (*Transmit)(netchan_t *, int, byte *);" not in h:
        errs.append("diff_harness.c must compare Transmit's result in the crowded case")
    send = function_body(src[CLHW], "HWCL_SendCmd")
    if not re.search(r"\tif \(HWNetchan_Transmit \(&hwcl_netchan, buf\.cursize, buf\.data\)\)\n\t\{\n"
                     r"(?:.*\n)*?\t\tHWCL_PredRecord \(&hwcl_pred, sequence, &sent\);\n(?:.*\n)*?\t\}\n"
                     r"\telse\n\t\tHWCL_PredChoke \(&hwcl_pred\);\n", send):
        errs.append("HWCL_SendCmd must record the move only when Transmit says it went out, and mark the "
                    "tick choked otherwise")
    return errs


def build_and_run(cc, src, td):
    try:
        prog = (PRELUDE + usercmd_typedef(src[CLHW]) + src[INC] + STUBS
                + function_body(src[CLHW], "HWCL_SendCmd") + HARNESS)
    except ValueError as e:
        return ["extraction: %s" % e], ""
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(prog)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c), *prediction_lib(td), "-lm"], capture_output=True, text=True)
    if r.returncode:
        return ["does not build:\n" + r.stderr[-3000:]], ""
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return [l for l in r.stdout.splitlines() if l.startswith("FAIL")] or ["harness failed"], r.stdout
    return [], r.stdout


def check(cc, src, td):
    errs = source_checks(src)
    run_errs, out = build_and_run(cc, src, td)
    return errs + run_errs, out


def sub(src, path, old, new):
    if old not in src[path]:
        raise SystemExit("FAIL: mutant anchor not found in %s: %r" % (path, old))
    out = dict(src)
    out[path] = src[path].replace(old, new, 1)
    return out


PRE_FIX_SEND = """	HWNetchan_Transmit (&hwcl_netchan, buf.cursize, buf.data);
	if (hwcl_netchan.outgoing_sequence != sequence)
	{"""

MUTANTS = [
    ("the pre-fix HWCL_SendCmd: recorded whenever the sequence advanced",
     lambda s: sub(sub(s, CLHW, "\tif (HWNetchan_Transmit (&hwcl_netchan, buf.cursize, buf.data))\n\t{", PRE_FIX_SEND),
                   CLHW, "\t}\n\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n", "\t}\n")),
    ("a crowded tick is not marked choked",
     lambda s: sub(s, CLHW, "\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n", "")),
    ("the Rust module reports every payload sent",
     lambda s: sub(s, RS, "        sent_unreliable as c_int\n", "        1\n")),
    ("the Rust module reports an overflowed channel as sent",
     lambda s: sub(s, RS, "            );\n            return 0;\n        }", "            );\n            return 1;\n        }")),
    ("the C reference returns nothing",
     lambda s: sub(s, NETCHAN_C, "\treturn sent_unreliable;\n}", "}")),
    ("net.h declares it void",
     lambda s: sub(s, NET_H, "qboolean Netchan_Transmit (netchan_t", "void Netchan_Transmit (netchan_t")),
    ("hwsv's shim drops the result",
     lambda s: sub(s, SHIM, "\treturn HWNetchan_Transmit (chan, length, data);", "\tHWNetchan_Transmit (chan, length, data);\n\treturn 1;")),
    ("the differential harness loses the crowded case",
     lambda s: sub(s, HARNESS_C, '\trun_case("reliable crowds out the unreliable", scenario_crowded);\n', "")),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    src = load()
    with tempfile.TemporaryDirectory() as td:
        errs, out = check(cc, src, td)
        if errs:
            sys.exit("FAIL:\n  " + "\n  ".join(errs))
        if args.no_mutants:
            return
        blind = [name for name, mut in MUTANTS if not check(cc, mut(src), td)[0]]
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        pre = [e for e in check(cc, MUTANTS[0][1](src), td)[0] if e.startswith("FAIL")]
    print("PASS a move the netchan crowds out is not recorded as sent (#652): %s. Pre-fix: %s. %d mutants caught"
          % (out.splitlines()[0], "; ".join(e[6:] for e in pre[:2]) or "?", len(MUTANTS)))


if __name__ == "__main__":
    main()
