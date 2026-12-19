#!/usr/bin/env python3
"""Flick stick computes as Ironwail's, and an older config.cfg carries over
(GitHub #1269).

joy_flick_adjust_speed and joy_flick_recenter had Ironwail's names and
archive flags but other meanings: adjust speed was a gain on tracking
(default 1), so an Ironwail config's `30` turned the view 30 times as far as
the stick; recenter was a per-second pull on pitch.  Upstream's adjust speed
is a rate, the share per second of the stick rotation still owed that each
frame turns, and its recenter is the 0..1 fraction of the pitch held at a
flick's start that the flick takes off.  The fix ports Ironwail's flick
block whole, which also brings its ease-out curve and its per-frame noise
filter.

Two checks, compiled with cc:

1. Differential.  The real IN_FlickStickUpdate and its helpers out of
   engine/h2shared/in_sdl.c, and a frozen copy of Ironwail's flick block
   (in_sdl.c IN_JoyMove, origin/master d5979e28, below), are driven through
   the same stick traces and cvar settings; yaw and pitch must agree every
   frame.  With --ironwail DIR (or $IRONWAIL_DIR) the frozen copy is also
   compared against that checkout's origin/master, read by ref, so upstream
   drift fails here instead of passing silently.
2. Meaning, on our build alone: an Ironwail config's adjust speed 30 turns
   the view exactly as far as the stick turned, half of it on the first
   frame at 60 fps, all of it at once at 0 or on a long frame; recenter
   0.5 halves the pitch a flick started at, 1 and above levels it, 0 and
   below leave it; the defaults are 30.0 and 0.0, archived.

There is no config migration: an older config.cfg's `joy_flick_adjust_speed
"1.0"` now reads as a rate of 1, and USAGE.md tells the reader to reset it.

Every run also applies a list of mutations in memory and requires each to
be caught, plus a control that must still pass.

  python3 tools/test_flick_stick.py
  python3 tools/test_flick_stick.py --ironwail ../ironwail
"""
from pathlib import Path
import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile

SRC = "engine/h2shared/in_sdl.c"
FILES = [SRC]

IRONWAIL_REF = "origin/master"
IRONWAIL_FILE = "Quake/in_sdl.c"

# Ironwail origin/master d5979e28, Quake/in_sdl.c, IN_JoyMove's flick block
# (GPL-2.0-or-later, Copyright (C) 1996-2001 Id Software, Inc. and the
# QuakeSpasm and Ironwail authors).  Kept verbatim as the oracle;
# --ironwail checks it still matches upstream.
IW_EASING = r'''static float IN_FlickStickEasing (float frac)
{
	frac = 1.f - frac;
	frac = 1.f - frac * frac;
	return frac;
}'''

IW_BLOCK = r'''	// handle flick stick if enabled
	if (joy_flick.value && gyro_present && gyro_enable.value)
	{
		float		angle, scale, lerp_frac, delta;
		qboolean	isactive, wasactive;

		// get current stick position in polar coordinates
		angle = NormalizeAngle (RAD2DEG (atan2 (lookRaw.y, lookRaw.x)) + 90.f);
		scale = IN_AxisMagnitude (lookRaw);

		// handle state transitions
		isactive = scale > joy_flick_deadzone.value;
		wasactive = flick.prev_scale > joy_flick_deadzone.value;
		if (isactive != wasactive)
		{
			if (!wasactive) // start new flick
			{
				flick.prev_lerp_frac = 0.f;
				flick.yaw = angle;
				flick.pitch = cl.viewangles[PITCH];
			}
		}
		else if (isactive) // continuous adjustments
		{
			delta = AngleDifference (angle, flick.prev_angle);
			if (joy_flick_noise_thresh.value > 0.f) // filter small movements
			{
				float filter_scale = fabs (delta) / joy_flick_noise_thresh.value;
				if (filter_scale < 1.f)
				{
					filter_scale = LERP (0.05f, 1.f, filter_scale * filter_scale);
					delta *= filter_scale;
					angle = NormalizeAngle (flick.prev_angle + delta);
				}
			}
			flick.yaw_delta += delta;
		}

		// apply yaw adjustment
		if (joy_flick_adjust_speed.value > 0.f)
			delta = flick.yaw_delta * q_min (1.0, host_rawframetime * joy_flick_adjust_speed.value);
		else
			delta = flick.yaw_delta;
		if (fabs (delta) > 0.01)
		{
			cl.viewangles[YAW] -= delta;
			flick.yaw_delta -= delta;
		}

		// advance angle animation
		if (joy_flick_time.value > 0.f)
		{
			lerp_frac = flick.prev_lerp_frac + host_rawframetime / joy_flick_time.value;
			lerp_frac = CLAMP (0.f, lerp_frac, 1.f);
		}
		else
			lerp_frac = 1.f;

		delta = IN_FlickStickEasing (lerp_frac) - IN_FlickStickEasing (flick.prev_lerp_frac);
		cl.viewangles[YAW] -= flick.yaw * delta;
		cl.viewangles[PITCH] -= flick.pitch * delta * CLAMP (0.f, joy_flick_recenter.value, 1.f);

		// update state
		flick.prev_scale = scale;
		flick.prev_angle = angle;
		flick.prev_lerp_frac = lerp_frac;
	}'''

# Ironwail's own definitions of what the block calls (mathlib.c, mathlib.h,
# common.h's GNU variants, in_sdl.c's IN_AxisMagnitude and flick state).
IW_PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <string.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef int qboolean;
#define true 1
#define false 0
typedef float vec_t;
typedef struct { float x, y; } joyaxis_t;
typedef struct { float value; } cvar_t;
#define PITCH 0
#define YAW 1
#define RAD2DEG(a)		((a) * (180.0 / M_PI))
#define LERP(a, b, t) ((a) + ((b)-(a))*(t))
#define q_min(a,b) ({                   \
	const __typeof((a) + (b)) a_ = (a); \
	const __typeof((a) + (b)) b_ = (b); \
	(a_ < b_) ? a_ : b_;                \
})
#define CLAMP(_minval, x, _maxval) ({                                \
	const __typeof((_minval) + (x) + (_maxval)) x_      = (x);       \
	const __typeof((_minval) + (x) + (_maxval)) valmin_ = (_minval); \
	const __typeof((_minval) + (x) + (_maxval)) valmax_ = (_maxval); \
	(x_ < valmin_) ? valmin_ :                                       \
	(x_ > valmax_) ? valmax_ : x_;                                   \
})
static float NormalizeAngle (float degrees)
{
	degrees += 180.f;
	degrees -= floor (degrees * (1.f/360.f)) * 360.f;
	degrees -= 180.f;
	return degrees;
}
static float AngleDifference (float dega, float degb)
{
	return NormalizeAngle (dega - degb);
}
static vec_t IN_AxisMagnitude(joyaxis_t axis)
{
	vec_t magnitude = sqrtf((axis.x * axis.x) + (axis.y * axis.y));
	return magnitude;
}
static struct { float viewangles[3]; } cl;
static double host_rawframetime;
static qboolean gyro_present = true;
static cvar_t joy_flick = { 1 }, gyro_enable = { 1 };
static cvar_t joy_flick_time, joy_flick_recenter, joy_flick_deadzone,
	joy_flick_noise_thresh, joy_flick_adjust_speed;
static struct
{
	float	yaw;
	float	pitch;
	float	yaw_delta;
	float	prev_lerp_frac;
	float	prev_angle;
	float	prev_scale;
} flick;
static void IN_ResetFlickState (void)
{
	memset (&flick, 0, sizeof (flick));
}
'''

IW_STEP = r'''
static void step (float lx, float ly, double dt)
{
	joyaxis_t lookRaw;
	lookRaw.x = lx;
	lookRaw.y = ly;
	host_rawframetime = dt;
''' + "@@BLOCK@@" + r'''
}
'''

OURS_PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <string.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef int qboolean;
#define true 1
#define false 0
#define q_min(a, b)	(((a) < (b)) ? (a) : (b))
typedef struct { const char *name; const char *string; int flags; float value; int integer; } cvar_t;
#define PITCH 0
#define YAW 1
static struct { float viewangles[3]; } cl;
static cvar_t joy_flick_time, joy_flick_recenter, joy_flick_deadzone,
	joy_flick_noise_thresh, joy_flick_adjust_speed;
'''

OURS_STEP = r'''
static void step (float lx, float ly, double dt)
{
	IN_FlickStickUpdate (lx, ly, dt);
}
'''

DT = 1.0 / 60

# Defaults as both engines ship them.
DEFAULTS = {"time": 0.125, "recenter": 0.0, "deadzone": 0.9, "noise": 2.0, "adjust": 30.0}


def stick(deg, mag=1.0):
    """Stick pushed toward deg (0 up, 90 right) as SDL reports it: y down."""
    r = math.radians(deg)
    return (mag * math.sin(r), -mag * math.cos(r))


def flick_and_twist(target, twist, hold=20, twist_frames=20, settle=60, release=10,
                    dt=DT, mag=1.0):
    frames = [(*stick(target, mag), dt) for _ in range(hold)]
    for i in range(1, twist_frames + 1):
        frames.append((*stick(target + twist * i / twist_frames, mag), dt))
    frames += [(*stick(target + twist, mag), dt) for _ in range(settle)]
    frames += [(0.0, 0.0, dt) for _ in range(release)]
    return frames


def scenario(name, frames, pitch0=0.0, **cv):
    c = dict(DEFAULTS)
    c.update(cv)
    return {"name": name, "frames": frames, "pitch0": pitch0, "cv": c}


def jitter_frames(base, amps, dt=DT):
    """Hold the stick at base, wobbling by the given degrees frame to frame."""
    return [(*stick(base), dt) for _ in range(12)] + \
           [(*stick(base + a), dt) for a in amps] + [(0.0, 0.0, dt)] * 4


SCENARIOS = [
    scenario("defaults: flick right, twist +60", flick_and_twist(90, 60)),
    scenario("Ironwail config: adjust 30, recenter 0.5, pitch 30",
             flick_and_twist(90, 60), pitch0=30.0, recenter=0.5),
    scenario("adjust 0 turns at once", flick_and_twist(-45, 60), adjust=0.0),
    scenario("adjust 5, slow", flick_and_twist(135, -80, settle=200), adjust=5.0),
    scenario("adjust 30 on 0.1 s frames clamps to 1", flick_and_twist(90, 60, dt=0.1)),
    scenario("recenter 1", flick_and_twist(30, 0), pitch0=25.0, recenter=1.0),
    scenario("recenter 2 clamps to 1", flick_and_twist(30, 0), pitch0=25.0, recenter=2.0),
    scenario("recenter -1 clamps to 0", flick_and_twist(30, 0), pitch0=25.0, recenter=-1.0),
    scenario("recenter 0.25, negative pitch", flick_and_twist(-170, 30), pitch0=-40.0,
             recenter=0.25),
    scenario("flick time 0 is instant", flick_and_twist(120, 20), time=0.0, pitch0=10.0,
             recenter=0.5),
    scenario("flick time 0.5, released mid-flick",
             [(*stick(-90), DT)] * 3 + [(0.0, 0.0, DT)] * 40, time=0.5, pitch0=12.0,
             recenter=0.5),
    scenario("twist across the 180 wrap", flick_and_twist(170, 40)),
    scenario("twist across the 180 wrap, other way", flick_and_twist(-170, -40)),
    scenario("noise 0: no filter", jitter_frames(60, [0.5, -0.3, 1.0, 0.2, -1.5, 0.7]),
             noise=0.0),
    scenario("noise 5: small moves damped", jitter_frames(60, [0.5, -0.3, 1.0, 0.2, -1.5, 0.7, 6.0, 12.0]),
             noise=5.0),
    scenario("deadzone 0.5, stick at 0.6", flick_and_twist(45, 30, mag=0.6), deadzone=0.5),
    scenario("stick at 0.6 under deadzone 0.9 never flicks", flick_and_twist(45, 30, mag=0.6)),
    scenario("stick exactly on the deadzone is not past it", flick_and_twist(45, 30, mag=0.5),
             deadzone=0.5),
    scenario("two flicks back to back",
             flick_and_twist(90, 20, settle=10, release=3) + flick_and_twist(-90, -20, settle=10),
             pitch0=20.0, recenter=0.5),
    scenario("ragged frame times",
             [(*stick(60 + 2.5 * i), dt) for i, dt in
              enumerate([0.004, 0.03, 0.011, 0.05, 0.002, 0.07, 0.016] * 6)] +
             [(0.0, 0.0, 0.02)] * 5, pitch0=-15.0, recenter=0.75, adjust=12.0),
]


def driver_c():
    lines = ["struct frame { float lx, ly; double dt; };",
             "struct sc { float time, recenter, deadzone, noise, adjust, pitch0; int n; const struct frame *f; };"]
    for i, s in enumerate(SCENARIOS):
        lines.append(f"static const struct frame f{i}[] = {{")
        lines += [f"\t{{ {lx!r}f, {ly!r}f, {dt!r} }}," for lx, ly, dt in s["frames"]]
        lines.append("};")
    lines.append("static const struct sc sc[] = {")
    for i, s in enumerate(SCENARIOS):
        c = s["cv"]
        lines.append(f"\t{{ {c['time']!r}f, {c['recenter']!r}f, {c['deadzone']!r}f, "
                     f"{c['noise']!r}f, {c['adjust']!r}f, {s['pitch0']!r}f, "
                     f"{len(s['frames'])}, f{i} }},")
    lines.append("};")
    lines.append(r'''
int main (void)
{
	unsigned s;
	int i;
	for (s = 0; s < sizeof(sc) / sizeof(sc[0]); s++)
	{
		joy_flick_time.value = sc[s].time;
		joy_flick_recenter.value = sc[s].recenter;
		joy_flick_deadzone.value = sc[s].deadzone;
		joy_flick_noise_thresh.value = sc[s].noise;
		joy_flick_adjust_speed.value = sc[s].adjust;
		IN_ResetFlickState ();
		cl.viewangles[PITCH] = sc[s].pitch0;
		cl.viewangles[YAW] = 0;
		for (i = 0; i < sc[s].n; i++)
		{
			step (sc[s].f[i].lx, sc[s].f[i].ly, sc[s].f[i].dt);
			printf ("%u %d %.6f %.6f\n", s, i, cl.viewangles[YAW], cl.viewangles[PITCH]);
		}
	}
	return 0;
}
''')
    return "\n".join(lines)


def compile_run(cc, workdir, tag, source):
    c = Path(workdir) / f"{tag}.c"
    exe = Path(workdir) / tag
    c.write_text(source)
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                        "-o", str(exe), str(c), "-lm"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return None, r.stderr[-2000:]
    out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout
    return parse_trace(out), None


def parse_trace(out):
    trace = {}
    for line in out.splitlines():
        s, f, yaw, pitch = line.split()
        trace.setdefault(int(s), []).append((float(yaw), float(pitch)))
    return trace


def extract_ours(src, errors):
    parts = []
    m = re.search(r"static struct\n\{\n\tfloat\tyaw;.*?\n\} flick;\n", src, re.S)
    if not m:
        errors.append("the flick state struct (static struct { float yaw; ... } flick;) is missing")
    else:
        parts.append(m.group(0))
    for sig in (r"static void IN_ResetFlickState \(void\)",
                r"static float IN_FlickNormalizeAngle \(float degrees\)",
                r"static float IN_FlickStickEasing \(float frac\)",
                r"static void IN_FlickStickUpdate \(float lx, float ly, double dt\)"):
        m = re.search(sig + r"\n\{.*?\n\}\n", src, re.S)
        if not m:
            errors.append(f"{sig} not found")
        else:
            parts.append(m.group(0))
    return "\n".join(parts)


def run_differential(ours_trace, iw_trace, errors):
    for i, s in enumerate(SCENARIOS):
        a, b = ours_trace.get(i, []), iw_trace.get(i, [])
        if len(a) != len(b):
            errors.append(f"{s['name']}: {len(a)} frames against Ironwail's {len(b)}")
            continue
        for f, ((y0, p0), (y1, p1)) in enumerate(zip(a, b)):
            if abs(y0 - y1) > 1e-3 or abs(p0 - p1) > 1e-3:
                errors.append(f"{s['name']}, frame {f}: yaw {y0:+.4f} pitch {p0:+.4f}, "
                              f"Ironwail yaw {y1:+.4f} pitch {p1:+.4f}")
                break


def find(name):
    for i, s in enumerate(SCENARIOS):
        if s["name"] == name:
            return i, s
    raise KeyError(name)


def run_meaning(trace, errors):
    """What the two cvars mean, read off our trace alone."""
    def tr(name):
        return trace.get(find(name)[0], [])

    # An Ironwail config's adjust speed 30: the view turns as far as the stick
    # (90 flick + 60 twist), not 30 times the twist.
    for name in ("defaults: flick right, twist +60",
                 "Ironwail config: adjust 30, recenter 0.5, pitch 30",
                 "adjust 0 turns at once", "adjust 5, slow",
                 "adjust 30 on 0.1 s frames clamps to 1"):
        i, s = find(name)
        t = trace.get(i)
        if not t:
            errors.append(f"{name}: no trace")
            continue
        frames = s["frames"]
        lx, ly, _ = frames[0]
        target = math.degrees(math.atan2(lx, -ly))
        twist = {"adjust 0 turns at once": 60, "adjust 5, slow": -80}.get(name, 60)
        want = -(target + twist)
        # Ironwail stops paying once a frame's share is under 0.01 degrees,
        # so up to 0.01 / share stays owed.
        adjust, dt = s["cv"]["adjust"], frames[-1][2]
        share = min(1.0, adjust * dt) if adjust > 0 else 1.0
        if abs(t[-1][0] - want) > 0.01 / share + 0.005:
            errors.append(f"{name}: the view turned {t[-1][0]:+.3f}, want {want:+.3f} "
                          f"(the flick plus the stick's own twist)")
    # First twist frame: the stick moved 3 degrees; adjust 30 at 60 fps turns
    # half of what is owed, adjust 0 all of it, a 0.1 s frame all of it.
    for name, share in (("defaults: flick right, twist +60", 0.5),
                        ("adjust 0 turns at once", 1.0),
                        ("adjust 30 on 0.1 s frames clamps to 1", 1.0)):
        t = tr(name)
        if len(t) < 21:
            errors.append(f"{name}: trace too short")
            continue
        turned = t[20][0] - t[19][0]
        if abs(turned - (-3.0 * share)) > 0.01:
            errors.append(f"{name}: first twist frame turned {turned:+.4f}, want "
                          f"{-3.0 * share:+.4f} ({share:g} of the 3 degrees owed)")
    # Recenter: the fraction of the starting pitch one flick takes off.
    for name, pitch0, frac in (("Ironwail config: adjust 30, recenter 0.5, pitch 30", 30.0, 0.5),
                               ("recenter 1", 25.0, 1.0),
                               ("recenter 2 clamps to 1", 25.0, 1.0),
                               ("recenter -1 clamps to 0", 25.0, 0.0),
                               ("recenter 0.25, negative pitch", -40.0, 0.25),
                               ("defaults: flick right, twist +60", 0.0, 0.0)):
        t = tr(name)
        if not t:
            errors.append(f"{name}: no trace")
            continue
        want = pitch0 * (1 - frac)
        if abs(t[-1][1] - want) > 1e-3:
            errors.append(f"{name}: pitch ended {t[-1][1]:+.4f}, want {want:+.4f}")
    # ...and it is spread over the flick on the yaw's easing, not a pull that
    # keeps going: halfway through the default 0.125 s flick, 3 frames in,
    # ease-out has 1-(1-0.4)^2 = 0.64 of it done.
    t = tr("Ironwail config: adjust 30, recenter 0.5, pitch 30")
    if len(t) > 2:
        want = 30.0 - 30.0 * 0.5 * (1 - (1 - 3 / 7.5) ** 2)
        if abs(t[2][1] - want) > 1e-3:
            errors.append(f"recenter 0.5 three frames into a flick: pitch {t[2][1]:+.4f}, "
                          f"want {want:+.4f} (ease-out over joy_flick_time)")
    t = tr("stick at 0.6 under deadzone 0.9 never flicks")
    if t and any(abs(y) > 1e-6 for y, _ in t):
        errors.append("a stick under joy_flick_deadzone turned the view")
    t = tr("stick exactly on the deadzone is not past it")
    if t and any(abs(y) > 1e-6 for y, _ in t):
        errors.append("a stick exactly on joy_flick_deadzone flicked; Ironwail needs it past")


def check_source(src, errors):
    for decl in ('cvar_t	joy_flick_recenter     = {"joy_flick_recenter",     "0.0",   CVAR_ARCHIVE};',
                 'cvar_t	joy_flick_adjust_speed = {"joy_flick_adjust_speed", "30.0",  CVAR_ARCHIVE};'):
        if decl not in src:
            errors.append(f"declaration missing or changed: {decl}")
    if "\tCvar_SetCallback (&joy_flick, IN_JoyFlickChanged);\n" not in src:
        errors.append("joy_flick must reset the flick state when it changes, as Ironwail's Joy_Flick_f")
    m = re.search(r"\tif \(joy_flick\.value\)\n\t\{.*?\n\t\}\n\telse\n\t\{\n(.*?)\n\t\}\n", src, re.S)
    if not m or "IN_ResetFlickState ();" not in m.group(1):
        errors.append("the non-flick look path must reset the flick state, as Ironwail's")
    m = re.search(r"static void IN_CloseGamepad \(qboolean led_off\)\n\{.*?\n\}\n", src, re.S)
    if not m or "IN_ResetFlickState ();" not in m.group(0):
        errors.append("closing the gamepad must reset the flick state, as Ironwail's")


def run_checks(texts, cc, workdir, tag, iw_trace):
    errors = []
    src = texts[SRC]
    check_source(src, errors)
    body = extract_ours(src, errors)
    if errors:
        return errors
    trace, err = compile_run(cc, workdir, tag, OURS_PRELUDE + body + OURS_STEP + driver_c())
    if err:
        return ["IN_FlickStickUpdate does not compile:\n" + err]
    run_differential(trace, iw_trace, errors)
    run_meaning(trace, errors)
    return errors


MUTANTS = [
    ("adjust speed back to a gain (the #1269 bug)",
     "delta = flick.yaw_delta * q_min (1.0, dt * joy_flick_adjust_speed.value);",
     "delta = flick.yaw_delta * joy_flick_adjust_speed.value;"),
    ("adjust speed share not clamped to 1",
     "q_min (1.0, dt * joy_flick_adjust_speed.value)", "(dt * joy_flick_adjust_speed.value)"),
    ("adjust speed 0 never turns",
     "\telse\n\t\tdelta = flick.yaw_delta;\n", "\telse\n\t\tdelta = 0;\n"),
    ("owed rotation not paid down",
     "\t\tflick.yaw_delta -= delta;\n", ""),
    ("small owed rotation never gated",
     "if (fabs (delta) > 0.01)", "if (1)"),
    ("recenter not clamped above",
     "joy_flick_recenter.value > 1.f ? 1.f : joy_flick_recenter.value",
     "joy_flick_recenter.value"),
    ("recenter not clamped below",
     "(joy_flick_recenter.value < 0.f ? 0.f :", "(0 ? 0.f :"),
    ("recenter back to a per-second pull (the #1269 bug)",
     "cl.viewangles[PITCH] -= flick.pitch * delta *",
     "cl.viewangles[PITCH] -= cl.viewangles[PITCH] * dt *"),
    ("recenter reads the current pitch, not the flick's start",
     "cl.viewangles[PITCH] -= flick.pitch * delta *",
     "cl.viewangles[PITCH] -= cl.viewangles[PITCH] * delta *"),
    ("flick start pitch not captured",
     "\t\t\tflick.pitch = cl.viewangles[PITCH];\n", ""),
    ("smoothstep instead of Ironwail's ease-out",
     "\tfrac = 1.f - frac;\n\tfrac = 1.f - frac * frac;\n\treturn frac;",
     "\treturn frac * frac * (3.f - 2.f * frac);"),
    ("flick time 0 not instant",
     "\telse\n\t\tlerp_frac = 1.f;\n", "\telse\n\t\tlerp_frac = flick.prev_lerp_frac;\n"),
    ("noise filter floor 0 instead of 0.05",
     "filter_scale = 0.05f + (1.f - 0.05f) *", "filter_scale = 0.f + (1.f - 0.f) *"),
    ("noise filter linear instead of squared",
     "* (filter_scale * filter_scale);", "* filter_scale;"),
    ("noise filter does not move the remembered angle",
     "\t\t\t\tangle = IN_FlickNormalizeAngle (flick.prev_angle + delta);\n", ""),
    ("stick twist not wrapped at 180",
     "delta = IN_FlickNormalizeAngle (angle - flick.prev_angle);",
     "delta = angle - flick.prev_angle;"),
    ("on the deadzone counts as past it",
     "isactive = scale > joy_flick_deadzone.value;", "isactive = scale >= joy_flick_deadzone.value;"),
    ("stick right turns left",
     "atan2 (ly, lx) * (180.0 / M_PI) + 90.f", "atan2 (ly, -lx) * (180.0 / M_PI) - 90.f"),
    ("adjust speed default back to 1.0",
     '{"joy_flick_adjust_speed", "30.0",  CVAR_ARCHIVE}', '{"joy_flick_adjust_speed", "1.0",   CVAR_ARCHIVE}'),
    ("recenter default nonzero",
     '{"joy_flick_recenter",     "0.0",   CVAR_ARCHIVE}', '{"joy_flick_recenter",     "0.5",   CVAR_ARCHIVE}'),
    ("adjust speed not archived",
     '"30.0",  CVAR_ARCHIVE}', '"30.0",  0}'),
    ("joy_flick toggle keeps a stale flick",
     "\tCvar_SetCallback (&joy_flick, IN_JoyFlickChanged);\n", ""),
    ("closing the pad keeps a stale flick",
     "\tgp_has_gyro = false;\n\tIN_ResetFlickState ();\n}", "\tgp_has_gyro = false;\n}"),
]


def iw_block_from(text):
    lines = text.split("\n")
    try:
        a = lines.index("\t// handle flick stick if enabled")
        b = lines.index("\telse // traditional joystick look", a)
    except ValueError:
        return None
    return "\n".join(lines[a:b])


def iw_easing_from(text):
    m = re.search(r"static float IN_FlickStickEasing \(float frac\)\n\{.*?\n\}", text, re.S)
    return m.group(0) if m else None


def check_upstream(ironwail):
    """The frozen copy against the checkout's origin/master, read by ref."""
    r = subprocess.run(["git", "-C", ironwail, "show", f"{IRONWAIL_REF}:{IRONWAIL_FILE}"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"FAIL: cannot read {IRONWAIL_REF}:{IRONWAIL_FILE} from {ironwail}: {r.stderr.strip()}")
    errs = []
    if iw_block_from(r.stdout) != IW_BLOCK:
        errs.append("Ironwail's flick block changed upstream; re-port it and refresh IW_BLOCK")
    if iw_easing_from(r.stdout) != IW_EASING:
        errs.append("Ironwail's IN_FlickStickEasing changed upstream; refresh IW_EASING")
    return errs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    ap.add_argument("--ironwail", default=os.environ.get("IRONWAIL_DIR"),
                    help="Ironwail checkout; its origin/master must match the frozen block")
    args = ap.parse_args()
    root = Path(args.root)
    texts = {f: (root / f).read_text() for f in FILES}
    src = texts[SRC]
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler (set CC)")

    upstream = "frozen copy only (no --ironwail)"
    if args.ironwail:
        errs = check_upstream(args.ironwail)
        if errs:
            sys.exit("FAIL:\n  " + "\n  ".join(errs))
        upstream = f"frozen copy matches {IRONWAIL_REF}"

    with tempfile.TemporaryDirectory() as tmp:
        iw_src = IW_PRELUDE + IW_EASING + "\n" + IW_STEP.replace("@@BLOCK@@", IW_BLOCK) + driver_c()
        iw_trace, err = compile_run(cc, tmp, "ironwail", iw_src)
        if err:
            sys.exit("FAIL: the frozen Ironwail block does not compile:\n" + err)
        # The oracle has to mean what #1269 says, or the differential proves nothing.
        oracle_errors = []
        run_meaning(iw_trace, oracle_errors)
        if oracle_errors:
            sys.exit("FAIL: the Ironwail oracle disagrees with the meaning checks:\n  "
                     + "\n  ".join(oracle_errors))

        errors = run_checks(texts, cc, tmp, "real", iw_trace)
        if errors:
            sys.exit("FAIL:\n  " + "\n  ".join(errors))
        control = src.replace("\tfrac = 1.f - frac;\n", "\tfrac = (1.f - frac);\n")
        if control == src or run_checks(dict(texts, **{SRC: control}), cc, tmp, "control", iw_trace):
            sys.exit("FAIL: the control mutation did not apply or was caught; the harness is broken")
        survived = []
        for i, (name, old, new, *where) in enumerate(MUTANTS):
            f = where[0] if where else SRC
            if texts[f].count(old) != 1:
                sys.exit(f"FAIL: mutation '{name}' no longer applies (its text is not in {f} exactly once); update the test")
            if not run_checks(dict(texts, **{f: texts[f].replace(old, new)}), cc, tmp, f"m{i}", iw_trace):
                survived.append(name)
        if survived:
            sys.exit("FAIL: mutations not caught:\n  " + "\n  ".join(survived))
    print(f"PASS flick stick computes as Ironwail's over {len(SCENARIOS)} traces ({upstream}); "
          f"adjust speed is a rate and recenter a per-flick fraction (#1269); "
          f"{len(MUTANTS)} mutations caught")


if __name__ == "__main__":
    main()
