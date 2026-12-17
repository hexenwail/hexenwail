#!/usr/bin/env python3
"""Zoom scales mouse and gyro sensitivity by the field of view (#766).

Compile SCR_ZoomedFov and SCR_ZoomFovScale from gl_screen.c against stub
globals, so the numbers checked are the shipped function's.
"""
from pathlib import Path
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
H2 = ROOT / "engine/h2shared"
errors = []


def body(src, signature):
    """The text of a top-level C function, from signature to its closing brace."""
    i = src.find(signature)
    if i < 0:
        return None
    m = re.compile(r"\n\}").search(src, i)
    return src[i:m.end()] if m else None


gl = (H2 / "gl_screen.c").read_text()
zf = body(gl, "static float SCR_ZoomedFov (void)")
zs = body(gl, "float SCR_ZoomFovScale (void)")
if not zf or not zs:
    errors.append("gl_screen.c must define SCR_ZoomedFov and SCR_ZoomFovScale")
else:

    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        errors.append("no C compiler on PATH to build the SCR_ZoomFovScale harness")
    else:
        harness = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef struct { float value; } cvar_t;
static struct { float zoom; } cl;
static cvar_t scr_fov, scr_zoomfov;
float SCR_ZoomFovScale (void);
%s
%s
int main (int argc, char **argv)
{
	scr_fov.value = (float)atof (argv[1]);
	scr_zoomfov.value = (float)atof (argv[2]);
	cl.zoom = (float)atof (argv[3]);
	printf ("%%.6f\n", SCR_ZoomFovScale ());
	return 0;
}
""" % (zf, zs)
        with tempfile.TemporaryDirectory() as td:
            c = os.path.join(td, "h.c")
            exe = os.path.join(td, "h")
            Path(c).write_text(harness)
            r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-o", exe, c, "-lm"],
                               capture_output=True, text=True)
            if r.returncode != 0:
                errors.append("SCR_ZoomFovScale harness did not compile:\n" + r.stderr)
            else:
                def run(fov, zfov, zoom):
                    out = subprocess.run([exe, str(fov), str(zfov), str(zoom)],
                                         capture_output=True, text=True, check=True)
                    return float(out.stdout)

                def want(fov, zfov, zoom):
                    s = zoom * zoom * (3 - 2 * zoom)
                    z = fov + (zfov - fov) * s
                    return math.tan(math.radians(z) / 2) / math.tan(math.radians(fov) / 2)

                cases = [
                    # (fov, zoom_fov, cl.zoom)
                    (90, 30, 0.0),   # not zoomed: exactly 1
                    (90, 30, 1.0),   # fully zoomed: tan15/tan45
                    (90, 30, 0.25),  # mid-ease: smoothstep, not linear (0.5 cannot tell them apart)
                    (110, 30, 1.0),
                    (90, 90, 1.0),   # zoom_fov == fov: 1
                    (60, 120, 1.0),  # zoom_fov wider than fov: > 1, as Ironwail
                ]
                for fov, zfov, zoom in cases:
                    got, exp = run(fov, zfov, zoom), want(fov, zfov, zoom)
                    if abs(got - exp) > 1e-4:
                        errors.append(f"SCR_ZoomFovScale fov={fov} zoom_fov={zfov} zoom={zoom}: "
                                      f"{got:.6f}, want {exp:.6f}")
                if abs(run(90, 30, 0.0) - 1.0) > 1e-6:
                    errors.append("SCR_ZoomFovScale must be exactly 1 when not zoomed")
                # degenerate fovs must not divide by zero or go negative
                for fov, zfov, zoom in ((0, 30, 1.0), (180, 30, 1.0), (90, 0, 1.0), (90, 180, 1.0)):
                    if run(fov, zfov, zoom) != 1.0:
                        errors.append(f"SCR_ZoomFovScale fov={fov} zoom_fov={zfov}: must fall back to 1")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS zoom sensitivity scale (#766)")
