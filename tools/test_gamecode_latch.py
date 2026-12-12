#!/usr/bin/env python3
"""sv_gamecode is latched at `map` on BOTH hosts, and only there (GitHub #737).

A campaign must finish on the gamecode it began with (ebd68cc11), so
PR_LatchGamecode() runs when a new game starts and nowhere else.  The client
built engine/hexen2/host_cmd.c, which latches in Host_Map_f; h2ded builds
engine/hexen2/server/host_cmd.c instead (engine/CMakeLists.txt swaps the two),
and that copy never latched, so a dedicated server followed the cvar at every
changelevel and load -- since #736, across three different game codes.

This is a source pin because no CI data can show the latch at runtime: every
sv_gamecode state but 0 is gated on a registered install, and the synthetic
-testdata install is never registered (FS_TestDataOptIn) nor can it carry the
pak state 2 needs.  tools/gamecode-latch-check.sh runs the same contract on
h2ded with retail data.

Checks, for each host_cmd.c:
  * Host_Map_f calls PR_LatchGamecode () before SV_SpawnServer ();
  * Host_Changelevel_f, Host_Changelevel2_f, Host_Restart_f and
    Host_Loadgame_f do not call it;
  * nothing else in the file calls it either.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
FILES = ("engine/hexen2/host_cmd.c", "engine/hexen2/server/host_cmd.c")
UNLATCHED = ("Host_Changelevel_f", "Host_Changelevel2_f", "Host_Restart_f", "Host_Loadgame_f")
LATCH = re.compile(r"\bPR_LatchGamecode\s*\(")
SPAWN = re.compile(r"\bSV_SpawnServer\s*\(")


def strip_comments(src):
    src = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def body(src, name):
    m = re.search(r"^static void %s \(void\)\s*\{(.*?)^\}" % re.escape(name), src, re.S | re.M)
    return m.group(1) if m else None


errors = []
for rel in FILES:
    src = strip_comments((ROOT / rel).read_text())

    m = body(src, "Host_Map_f")
    if m is None:
        errors.append("%s: Host_Map_f not found" % rel)
    else:
        latch, spawn = LATCH.search(m), SPAWN.search(m)
        if not latch:
            errors.append("%s: Host_Map_f must call PR_LatchGamecode () -- `map' starts a new game (#737)" % rel)
        elif not spawn or latch.start() > spawn.start():
            errors.append("%s: Host_Map_f must latch before SV_SpawnServer () loads the progs" % rel)

    for name in UNLATCHED:
        b = body(src, name)
        if b is None:
            errors.append("%s: %s not found" % (rel, name))
        elif LATCH.search(b):
            errors.append("%s: %s must not latch -- a campaign keeps the gamecode it began with" % (rel, name))

    if len(LATCH.findall(src)) > 1:
        errors.append("%s: PR_LatchGamecode () must be called only from Host_Map_f" % rel)

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS sv_gamecode latches at `map' only, on the client and on h2ded (#737)")
