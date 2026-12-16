#!/usr/bin/env python3
"""Gyro turns the view only where Ironwail's IN_GyroMove does, and mouse and
gyro slow with +zoom as Ironwail's IN_FovScale makes them (GitHub #766).

Ironwail (Quake/in_sdl.c IN_GyroMove) returns while paused, outside key_game
and in a cutscene, and multiplies the rate by IN_FovScale (); IN_MouseMove
multiplies sensitivity by the same scale; IN_JoyMove's look stick does not.

Two halves:
  * SCR_ZoomedFov and SCR_ZoomFovScale are cut out of gl_screen.c and
    compiled against stub globals, so the numbers checked are the shipped
    function's, not a re-derivation.
  * The gates and multiplications in in_sdl.c, and the software renderer's
    constant 1, are checked structurally (no SDL to link against).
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


# ---- 1. SCR_ZoomFovScale, compiled from gl_screen.c --------------------------
gl = (H2 / "gl_screen.c").read_text()
zf = body(gl, "static float SCR_ZoomedFov (void)")
zs = body(gl, "float SCR_ZoomFovScale (void)")
if not zf or not zs:
    errors.append("gl_screen.c must define SCR_ZoomedFov and SCR_ZoomFovScale")
else:
    calc = body(gl, "static void SCR_CalcRefdef (void)") or ""
    if "SCR_ZoomedFov ()" not in calc:
        errors.append("SCR_CalcRefdef must take its fov from SCR_ZoomedFov, so view and input agree")
    if "scr_zoomfov.value - scr_fov.value" in calc:
        errors.append("SCR_CalcRefdef must not blend the zoom fov a second time")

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

# ---- 2. the software renderer has no zoom ------------------------------------
sw = (H2 / "screen.c").read_text()
swb = body(sw, "float SCR_ZoomFovScale (void)")
if not swb or "return 1.f;" not in swb:
    errors.append("screen.c (WEBSOFT) must define SCR_ZoomFovScale returning 1, or that build fails to link")
if "float SCR_ZoomFovScale (void);" not in (H2 / "screen.h").read_text():
    errors.append("screen.h must declare SCR_ZoomFovScale")

# ---- 3. gates and multiplications in in_sdl.c --------------------------------
ins = (H2 / "in_sdl.c").read_text()
gy = body(ins, "static void IN_GyroMove (void)\n{")
if not gy:
    errors.append("in_sdl.c: IN_GyroMove not found")
else:
    def at(s):
        return gy.find(s)

    cal, joy = at("if (gyro_calibrating)"), at("if (!IN_JoyActive ())")
    pause = at("if (cl.paused || Key_GetDest () != key_game)")
    cut = at("if (cl.v.cameramode || cl.intermission)")
    turn = at("cl.viewangles[YAW]")
    if min(cal, joy, pause, cut, turn) < 0:
        errors.append("IN_GyroMove must gate on cl.paused, key_game, cl.v.cameramode and cl.intermission")
    else:
        if not (cal < pause and cal < cut):
            errors.append("gyro calibration must keep sampling ahead of the pause/menu/cutscene gates")
        if not (pause < turn and cut < turn):
            errors.append("the pause/menu/cutscene gates must come before the view is turned")
        # each gate returns
        for g in (pause, cut):
            if "return;" not in gy[g:g + 120]:
                errors.append("each IN_GyroMove gate must return")
    sc = at("SCR_ZoomFovScale ()")
    if sc < 0 or not (sc < turn):
        errors.append("IN_GyroMove must scale its rates by SCR_ZoomFovScale before turning")
    elif "yawrate   *= fovscale" not in gy or "pitchrate *= fovscale" not in gy:
        errors.append("IN_GyroMove must scale both yaw and pitch by the zoom scale")

mm = body(ins, "static void IN_MouseMove (usercmd_t *cmd, int mx, int my)")
if not mm or "mouse_x *= sensitivity.value * SCR_ZoomFovScale ();" not in mm \
        or "mouse_y *= sensitivity.value * SCR_ZoomFovScale ();" not in mm:
    errors.append("IN_MouseMove must multiply sensitivity by SCR_ZoomFovScale on both axes")

# Ironwail leaves the look stick alone; so do we.  Only the two call sites
# above, plus nothing else in the file.
if ins.count("SCR_ZoomFovScale ()") != 3:
    errors.append("SCR_ZoomFovScale must scale the mouse and gyro only (Ironwail leaves the stick alone)")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS gyro stops while paused, in menus and cutscenes; mouse and gyro slow with zoom (#766)")
