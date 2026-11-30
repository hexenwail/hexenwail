#!/usr/bin/env python3
"""A paused raindrop stays where it is (engine/hexen2/r_part.c, #340).

R_UpdateParticles steps a pt_rain drop by four adds of vel * .001 and one
of vel * (frametime - .004).  With the game paused frametime is 0, and the
two cancel only in exact arithmetic: in float each paused frame leaves a
residue, so a drop drifted by however many frames the pause lasted.  The
GL-against-SDL_GPU sweeps spawn their fixed particle set paused
(testparticles), and their raindrops then sat a fraction of a pixel apart run
to run, which flipped tools/oit-diff.sh's particle checks on both backends.

Checked:
  * the residue is real: the step, done in C float exactly as r_part.c does
    it, moves a drop at frametime 0 (so the guard is not cosmetic);
  * r_part.c runs that step only when frametime is not 0;
  * the rain collision test is outside that guard, so a drop spawned inside
    solid still dies while paused, as testparticles' comment says.

Stock python3 and a C compiler; lint.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "engine/hexen2/r_part.c"

PROBE = r'''
#include <stdio.h>
/* r_part.c's step, float throughout, frametime 0 */
int main (void)
{
	float org[3] = { 1234.5f, -567.25f, 89.125f }, start[3], vel[3] = { -280.0f, 120.0f, -400.0f };
	float frametime = 0.0f, vel0, vel1, vel2, drift = 0;
	int i, k, f;
	for (k = 0; k < 3; k++) start[k] = org[k];
	for (f = 0; f < 1000; f++)
	{
		vel0 = vel[0] * .001; vel1 = vel[1] * .001; vel2 = vel[2] * .001;
		for (i = 0; i < 4; i++) { org[0] += vel0; org[1] += vel1; org[2] += vel2; }
		org[0] += vel[0] * (frametime - .004);
		org[1] += vel[1] * (frametime - .004);
		org[2] += vel[2] * (frametime - .004);
	}
	for (k = 0; k < 3; k++) drift += (org[k] - start[k]) * (org[k] - start[k]);
	printf ("%g\n", drift);
	return 0;
}
'''


def main():
    errors = []
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "p.c"
        c.write_text(PROBE)
        exe = Path(td) / "p"
        subprocess.run([cc, "-O0", "-o", str(exe), str(c)], check=True)
        drift = float(subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout)
    if drift == 0.0:
        errors.append("the unguarded step no longer drifts at frametime 0 on this compiler -- the guard's "
                      "reason needs rechecking")

    src = re.sub(r"/\*.*?\*/", "", SRC.read_text(), flags=re.S)
    m = re.search(r"\bif \(p->type == pt_rain\)\s*\{(.*?)\n\t\t\}\s*else if \(p->type == pt_snow\)", src, re.S)
    if not m:
        errors.append("r_part.c: no `if (p->type == pt_rain) { ... } else if (p->type == pt_snow)` in "
                      "R_UpdateParticles")
    else:
        body = m.group(1)
        g = re.search(r"if \(frametime != 0\.0f\)\s*\{(.*?)\n\t\t\t\}", body, re.S)
        if not g or "vel0 = p->vel[0]*.001;" not in g.group(1) or "(frametime - .004)" not in g.group(1):
            errors.append("r_part.c: a raindrop's step must run only when frametime is not 0 -- paused, it "
                          "drifts by float residue (#340)")
        rest = body[g.end():] if g else body
        if "Mod_PointInLeaf (p->org, cl.worldmodel)" not in rest:
            errors.append("r_part.c: the rain collision test must stay outside the frametime guard, so a drop "
                          "inside solid still dies while paused")
        if g and "(frametime - .004)" in rest:
            errors.append("r_part.c: part of the rain step is outside the frametime guard")

    if errors:
        sys.exit("FAIL: " + "\nFAIL: ".join(errors))
    print("PASS a paused raindrop holds still: the unguarded step drifts %.3g units^2 in 1000 paused frames, "
          "r_part.c runs it only when frametime is not 0, and the collision test still runs (#340)" % drift)


if __name__ == "__main__":
    main()
