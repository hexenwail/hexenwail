#!/usr/bin/env python3
"""HexenWorld relaxes edict reuse only while no client is spawned (GitHub #569).

ED_Alloc and ED_Alloc_Temp reuse a slot freed in the first 2 s of server
time at once, for the burst of freeing and allocating while a map spawns.
HexenWorld's delta protocol has no "new entity in this slot" marker, so a
spawned client that sees a slot freed and reused with the same model lerps
the new entity from the old one.  SV_SpawnServer puts every client back to
connected before the progs run (on demo1 all 410 relaxed reuses were in the
spawn frame, no client spawned), so the relaxation is kept only while no
client is spawned.

This pins:
- both loops ask ED_RelaxedReuse, not `freetime < 2` directly;
- under H2W, ED_RelaxedReuse refuses once any client is cs_spawned, and still
  requires freetime < 2;
- outside H2W it is exactly the old `freetime < 2`, so Hexen II's policy
  (which has U_CLEAR_ENT) is unchanged.

A source pin; the live check is a HexenWorld join with no "no free edicts".
"""
from pathlib import Path
import re
import sys

src = (Path(__file__).resolve().parents[1] / "engine/h2shared/pr_edict.c").read_text()
errors = []

uses = re.findall(r"if \(e->free && \((.*?) \|\| sv\.time - e->freetime > 0\.5\)\)", src)
if len(uses) != 2 or any(u.strip() != "ED_RelaxedReuse (e)" for u in uses):
    errors.append("ED_Alloc and ED_Alloc_Temp must both test ED_RelaxedReuse (e); found %r" % uses)

m = re.search(r"#if defined\(H2W\)\s*static qboolean ED_RelaxedReuse \(const edict_t \*e\)\s*\{(.*?)\n\}\s*#else\s*"
              r"#define ED_RelaxedReuse\(e\)\s*\(\(e\)->freetime < 2\)\s*#endif", src, re.S)
if not m:
    errors.append("ED_RelaxedReuse: expected an H2W function and a non-H2W `freetime < 2` macro")
else:
    body = m.group(1)
    if "freetime >= 2" not in body:
        errors.append("ED_RelaxedReuse (H2W) no longer requires freetime < 2")
    if "cs_spawned" not in body or "return false" not in body:
        errors.append("ED_RelaxedReuse (H2W) no longer refuses once a client is spawned (#569)")

if errors:
    for e in errors:
        print("FAIL:", e)
    sys.exit(1)
print("PASS HexenWorld relaxes edict reuse only while no client is spawned; Hexen II unchanged (#569)")
