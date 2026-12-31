#!/usr/bin/env python3
"""HexenWorld moves are the only packets once signed on, so hwsv's lost-move
recovery counts in moves (GitHub #652, item 1).

hwsv's SV_ExecuteClientMessage recovers lost moves from the backups every
clc_move carries: with net_drop packets lost since the last one it runs
cl->lastcmd for each loss past two, then `oldest` if net_drop > 1 and `oldcmd`
if net_drop > 0.  net_drop is the netchan's count of lost *packets*.  It means
lost *moves* only if every packet is a move, which QuakeWorld's client
guaranteed.  HWCL_Frame also sent an empty packet every rendered frame, so:

  * a lost empty packet made the next move re-run `oldcmd`, a command the
    server had already run, and
  * a lost move followed by an empty packet that arrived left net_drop at 0
    for the next move, so the lost command never ran.

The Rust channel sends an empty packet only before signon, when CL_SendCmd
sends no moves and it is the only traffic. This compiles keepalive_due out
of net_chan.rs and the clc_move recovery block out of
hwsv's C replay oracle, verbatim, into a deterministic session -- a client at 60,
144 and 250 fps sending 72 Hz moves, a lossy link, the server running what
arrives -- and checks:

  * before signon the empty packets flow (the "new" handshake needs them)
    and no move goes out;
  * once signed on, every command the client sent is run exactly once, with
    one packet in 23 lost and with two moves lost back to back;
  * the pre-fix policy (an empty packet every frame) reproduces both halves
    of the bug: commands run twice and commands never run;

and pins the wiring: HWCL_Frame sends the empty packet only through
HWCL_TryChannelFrame, with cls.signon == SIGNONS, and CL_SendCmd sends no move
before signon, so exactly one of the two streams is on the wire at a time.

Every run also applies a list of mutations to the sources in memory and
requires each to be caught (the first is the pre-fix code), so a check that
has gone blind fails here. Requires python3, rustc and a C compiler; compatibility.yml.

  python3 tools/test_hw_keepalive_recovery.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLHW = "engine/hexen2/cl_hw.c"
CHANNEL = "engine/rust/src/net_chan.rs"
CLMAIN = "engine/rust/src/cl_input.rs"
# The sv_user_hw differential gate runs the Rust server against this same oracle.
SVUSER = "engine/rust/sv_user_hw/tests/sv_user_replay.c"

PRELUDE = r'''
#include <stdio.h>
#include <string.h>
typedef int qboolean;
extern int keepalive(int signed_on, int can_packet);
#define true 1
#define false 0

/* What the recovery block touches, nothing more: a command is its id. */
typedef struct { int id; int buttons; } usercmd_t;
typedef struct { usercmd_t lastcmd; } client_t;
static int net_drop;
#define MAXCMD 4096
static int runs[MAXCMD];
static void SV_RunCmd (usercmd_t *cmd) { if (cmd->id > 0 && cmd->id < MAXCMD) runs[cmd->id]++; }
#define SV_PreRunCmd()
#define SV_PostRunCmd()
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL: "); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

typedef struct { int seq; int is_move; usercmd_t oldest, oldcmd, cur; } packet_t;
#define MAXPK 16384
static packet_t pk[MAXPK];

typedef struct
{
	int	fps;
	int	lose_every;	/* lose every Nth packet; 0 none */
	int	lose_pair_at;	/* lose the two moves for these ticks; 0 none */
	/* results */
	int	pre_empty, post_empty;
	int	sent_cmds, twice, never, last_checked;
} session_t;

/* One second before signon, three after.  CL_SendCmd sends a move per tick
 * once signed on (cl_input.rs returns before signon); HWCL_Frame runs after the
 * frame's ticks and asks the Rust keepalive policy. */
static void run (session_t *S)
{
	const long long US = 1000000LL, tick = US / 72, frame = US / S->fps;
	long long now, accum = 0;
	int n = 0, seq = 1, cmd = 0, i, last_seq = 0, last_received_move = 0;
	usercmd_t hist[3];
	int have_hist = 0;
	client_t cl;

	memset (runs, 0, sizeof(runs));
	memset (&cl, 0, sizeof(cl));
	memset (hist, 0, sizeof(hist));
	S->pre_empty = S->post_empty = 0;
	for (now = frame; now <= 4 * US; now += frame)
	{
		qboolean signed_on = now > US;

		for (accum += frame; accum >= tick; accum -= tick)
		{
			usercmd_t cur;

			if (!signed_on)
				continue;
			cur.id = ++cmd;
			cur.buttons = 0;
			if (!have_hist)
			{
				hist[0] = hist[1] = hist[2] = cur;
				have_hist = 1;
			}
			pk[n].seq = seq++;
			pk[n].is_move = 1;
			pk[n].oldest = hist[1];
			pk[n].oldcmd = hist[2];
			pk[n].cur = cur;
			n++;
			hist[0] = hist[1];
			hist[1] = hist[2];
			hist[2] = cur;
			if (S->lose_pair_at && (cmd == S->lose_pair_at || cmd == S->lose_pair_at + 1))
				pk[n - 1].seq = -pk[n - 1].seq;	/* marked lost */
		}
		if (keepalive(signed_on, true))
		{
			pk[n].seq = seq++;
			pk[n].is_move = 0;
			n++;
			if (signed_on)
				S->post_empty++;
			else
				S->pre_empty++;
		}
	}
	S->sent_cmds = cmd;

	/* the server, in order, skipping what the link lost */
	for (i = 0; i < n; i++)
	{
		packet_t *p = &pk[i];
		int s = p->seq < 0 ? -p->seq : p->seq;

		if (p->seq < 0 || (S->lose_every && s % S->lose_every == 0))
			continue;
		net_drop = s - last_seq - 1;
		last_seq = s;
		if (!p->is_move)
			continue;
		sv_move (&cl, p->oldest, p->oldcmd, p->cur);
		last_received_move = p->cur.id;
	}

	/* Every command up to the last move the server read, which carries the
	 * backups for any loss before it. */
	S->twice = S->never = 0;
	for (i = 1; i <= last_received_move; i++)
	{
		if (runs[i] > 1)
			S->twice++;
		if (runs[i] == 0)
			S->never++;
	}
	S->last_checked = last_received_move;
}

int main (void)
{
	static const int fps[] = {60, 144, 250};
	int f;

	for (f = 0; f < 3; f++)
	{
		session_t S;

		memset (&S, 0, sizeof(S));
		S.fps = fps[f];
		run (&S);
		CHECK (S.pre_empty > 0, "%d fps: no empty packet before signon; the \"new\" handshake would stall", S.fps);
		CHECK (S.post_empty == 0, "%d fps: %d empty packets went out between moves after signon", S.fps, S.post_empty);
		CHECK (S.twice == 0 && S.never == 0 && S.last_checked > 200,
			"%d fps, no loss: %d commands ran twice, %d never (of %d)", S.fps, S.twice, S.never, S.last_checked);

		S.lose_every = 23;
		run (&S);
		CHECK (S.twice == 0, "%d fps, 1 packet in 23 lost: %d commands ran twice", S.fps, S.twice);
		CHECK (S.never == 0, "%d fps, 1 packet in 23 lost: %d commands never ran", S.fps, S.never);
		printf ("%d fps, 1 in 23 lost: %d commands, %d twice, %d never, %d empty after signon\n",
			S.fps, S.last_checked, S.twice, S.never, S.post_empty);

		S.lose_every = 0;
		S.lose_pair_at = 100;
		run (&S);
		CHECK (S.twice == 0 && S.never == 0,
			"%d fps, two moves lost back to back: %d twice, %d never", S.fps, S.twice, S.never);
	}
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def load():
    return {p: (ROOT / p).read_text() for p in (CLHW, CLMAIN, CHANNEL, SVUSER)}


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def recovery_block(svuser):
    """hwsv's clc_move handling, from SV_PreRunCmd to the lastcmd update."""
    m = re.search(r"\t\t\tSV_PreRunCmd\(\);\n.*?\t\t\tcl->lastcmd\.buttons = 0;[^\n]*\n", svuser, re.S)
    if not m:
        raise ValueError("clc_move recovery block not found in " + SVUSER)
    return ("static void sv_move (client_t *cl, usercmd_t oldest, usercmd_t oldcmd, usercmd_t newcmd)\n{\n"
            + m.group(0) + "}\n")


def source_checks(src):
    errs = []
    clhw = src[CLHW]
    try:
        frame = function_body(clhw, "HWCL_Frame")
    except ValueError as e:
        return [str(e)]
    if not re.search(r"if \(hwcl_state == hwcl_connected\)\s+Host_Propagate \(HWCL_TryChannelFrame "
                     r"\(&hwcl_netchan, cls\.signon == SIGNONS\)\);", frame):
        errs.append("HWCL_Frame must service only a connected channel with the final signon gate")
    if "HWNetchan_Transmit" in frame or frame.count("HWCL_TryChannelFrame") != 1:
        errs.append("HWCL_Frame must service the channel once without extra sends")
    if not re.search(r"if protocol::keepalive_due\(signed_on != 0, HWNetchan_CanPacket\(chan\) != 0\)"
                     r" \{\s+HWNetchan_Transmit\(chan, 0, core::ptr::null_mut\(\)\);", src[CHANNEL]):
        errs.append("channel must gate empty sends on signon and rate")
    m = re.search(r"if unsafe \{ HWCL_Active\(\) \} != 0 \{\s+if unsafe \{ \*f\.signon \} != 4 \{ return 0; \}", src[CLMAIN])
    if not m:
        errs.append("CL_SendCmd must send no HexenWorld move before signon (the empty packets carry the "
                    "handshake then)")
    return errs


def build_and_run(cc, src, td):
    try:
        prog = PRELUDE + recovery_block(src[SVUSER]) + HARNESS
    except ValueError as e:
        return ["extraction: %s" % e], ""
    policy = re.search(r"fn keepalive_due\([^)]*\) -> bool \{.*?\n        \}", src[CHANNEL], re.S)
    if not policy:
        return ["missing Rust keepalive policy"], ""
    obj = Path(td) / "policy.o"
    rust = policy.group() + '''
#[no_mangle]
pub extern "C" fn keepalive(signed_on: i32, can_packet: i32) -> i32 {
    keepalive_due(signed_on != 0, can_packet != 0) as i32
}
'''
    r = subprocess.run(["rustc", "--crate-type=lib", "--emit=obj", "-O", "-o", str(obj), "-"],
                       input=rust, capture_output=True, text=True)
    if r.returncode:
        return ["Rust policy does not build:\n" + r.stderr], ""
    c = Path(td) / "k.c"
    exe = Path(td) / "k"
    c.write_text(prog)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-parameter", "-o", str(exe), str(c), str(obj)], capture_output=True, text=True)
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


MUTANTS = [
    # the pre-fix behaviour: an empty packet every frame
    ("empty packet every frame (pre-fix)",
     lambda s: sub(s, CHANNEL, "!signed_on && can_packet", "can_packet")),
    ("no empty packet before signon",
     lambda s: sub(s, CHANNEL, "!signed_on && can_packet", "false")),
    ("channel bypasses keepalive_due",
     lambda s: sub(s, CHANNEL, "if protocol::keepalive_due(", "if true || protocol::keepalive_due(")),
    ("HWCL_Frame passes the wrong signon test",
     lambda s: sub(s, CLHW, "HWCL_TryChannelFrame (&hwcl_netchan, cls.signon == SIGNONS",
                   "HWCL_TryChannelFrame (&hwcl_netchan, cls.signon > 0")),
    ("CL_SendCmd sends moves before signon",
     lambda s: sub(s, CLMAIN, "if unsafe { *f.signon } != 4 { return 0; }", "")),
    # the harness must see the server's recovery: without it a loss is never recovered
    ("hwsv stops recovering from oldcmd",
     lambda s: sub(s, SVUSER, "\t\t\t\tif (net_drop > 0)\n\t\t\t\t\tSV_RunCmd (&oldcmd);\n", "")),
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
        pre_errs, pre_out = check(cc, MUTANTS[0][1](src), td)
    info = "; ".join(l for l in out.splitlines() if l.startswith("144 fps"))
    bug = "; ".join(l[6:] for l in pre_out.splitlines() if l.startswith("FAIL: 144 fps, 1 packet"))
    print("PASS HexenWorld lost-move recovery counts moves (#652): %s. Pre-fix: %s. %d mutants caught"
          % (info, bug or "?", len(MUTANTS)))


if __name__ == "__main__":
    main()
