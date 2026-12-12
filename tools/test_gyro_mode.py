#!/usr/bin/env python3
"""gyro_mode numbers its modes as Ironwail does, plus our stick mode as 4
(GitHub #723).

Ironwail's gyromode_t (Quake/input.h) is 0 button ignored, 1 button enables,
2 button disables, 3 button inverts direction; its IN_GyroMove negates the
whole scale while the button is held in mode 3, so yaw and pitch both turn
the other way, and any other value falls through its switch to "always on".
Before #723 this engine's 2 was "off while the look stick is deflected" and
its 3 "off while the button is held", so an Ironwail config got the wrong
mode.  Now 0-3 are Ironwail's and the stick mode is 4, the default, which
keeps a fresh install feeling as it did.

This compiles the real IN_GyroModeSign, IN_GyroMove and the +gyroactive
handlers out of engine/h2shared/in_sdl.c against stubs (a gyro reporting a
fixed rate, a look stick that is or is not deflected), then for every mode
in -1, 0, 1, 2, 2.5, 3, 4, 5, button held or not, and the stick centred,
deflected on X, deflected on Y, or exactly on the deadzone (not past it),
checks how far the view turned: the full amount, nothing, or exactly the
full amount reversed on both axes.  Also checks the default is 4, both
button spellings reach the same handlers, and joy_swapmovelook moves the
stick mode to the left stick.

It also compiles the real IN_GyroPeekConfig and IN_GyroModeChanged, which
carry an old config.cfg over (2 -> 4, 3 -> 2, only when config.cfg lacks
the in_gyro_cfgver marker), and replays the startup order against a stub
cvar system: peek at init, exec config.cfg, exec autoexec.cfg, then a later
console set.  A value autoexec.cfg or the console sets is never remapped,
and the marker is in memory afterwards so the next config write carries it.
Source checks pin the order the migration relies on: IN_Init peeks between
CFG_OpenConfig and CFG_CloseConfig, and the startup scripts exec config.cfg
before autoexec.cfg while host_startup_script is set.

Every run also applies a list of mutations in memory and requires each to
be caught, plus a control that must still pass.

Needs python3 and a C compiler (cc, gcc or clang, or $CC); lint.yml.

  python3 tools/test_gyro_mode.py
  python3 tools/test_gyro_mode.py --root DIR   # another tree
"""
from pathlib import Path
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

SRC = "engine/h2shared/in_sdl.c"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef int qboolean;
#define true 1
#define false 0
typedef struct { const char *name, *string; int flags; float value; int integer; } cvar_t;
#define CV(n, v) static cvar_t n = { #n, #v, 0, v, (int)(v) }
CV(gyro_enable, 1);
CV(gyro_mode, 4);
CV(gyro_turning_axis, 0);
CV(gyro_yawsensitivity, 1);
CV(gyro_pitchsensitivity, 1);
CV(gyro_noise_thresh, 0);
CV(gyro_calibration_x, 0);
CV(gyro_calibration_y, 0);
CV(gyro_calibration_z, 0);
CV(joy_swapmovelook, 0);
CV(joy_deadzone_look, 0.2);
CV(joy_invert, 0);
static void setv (cvar_t *c, float v) { c->value = v; c->integer = (int)v; }
static void Cvar_SetValueQuick (cvar_t *c, float v) { setv (c, v); }
static void Con_Printf (const char *fmt, ...) { (void)fmt; }

#define YAW 1
#define PITCH 0
static struct { float viewangles[3]; } cl;
static double host_frametime = 0.01;
static int pitchdrift_stops;
static void V_StopPitchDrift (void) { pitchdrift_stops++; }

typedef struct SDL_Gamepad SDL_Gamepad;
typedef enum { SDL_SENSOR_GYRO = 2 } SDL_SensorType;
typedef enum {
	SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY,
	SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY
} SDL_GamepadAxis;
static SDL_Gamepad *gp_active = (SDL_Gamepad *)1;
static qboolean gp_has_gyro = true;
static float gyro_data[3] = { 0.5f, 0.3f, 0.7f };	/* rad/s: pitch, yaw (Y), roll (Z) */
static qboolean SDL_GetGamepadSensorData (SDL_Gamepad *g, SDL_SensorType t, float *d, int n)
{
	int i;
	(void)g;
	if (t != SDL_SENSOR_GYRO || n != 3)
		return false;
	for (i = 0; i < 3; i++)
		d[i] = gyro_data[i];
	return true;
}
static float axes[4];
static float IN_GetAxis (SDL_GamepadAxis a) { return axes[a]; }
static qboolean IN_JoyActive (void) { return true; }
'''

HARNESS = r'''
static const float modes[] = { -1, 0, 1, 2, 2.5f, 3, 4, 5 };
int main (void)
{
	int m, held, stick, swap;
	for (swap = 0; swap <= 1; swap++)
	for (m = 0; m < (int)(sizeof(modes) / sizeof(modes[0])); m++)
	for (held = 0; held <= 1; held++)
	for (stick = 0; stick <= 3; stick++)
	{
		setv (&gyro_mode, modes[m]);
		setv (&joy_swapmovelook, swap);
		if (held)
			IN_GyroActiveDown_f ();
		else
			IN_GyroActiveUp_f ();
		axes[0] = axes[1] = axes[2] = axes[3] = 0;
		/* the look stick is the right one unless swapped; 1 deflects X,
		 * 2 deflects Y, 3 sits exactly on the deadzone (not past it) */
		if (stick == 1)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX] = 0.9f;
		else if (stick == 2)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY] = -0.9f;
		else if (stick == 3)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX] = joy_deadzone_look.value;
		cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
		IN_GyroMove ();
		printf ("%d %g %d %d %.6f %.6f\n", swap, modes[m], held, stick,
			cl.viewangles[YAW], cl.viewangles[PITCH]);
	}
	return 0;
}
'''

PRELUDE_MIG = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
typedef struct cvar_s {
	const char *name;
	char string[32];
	float value;
	int integer;
	void (*callback) (struct cvar_s *);
	const char *default_string;
} cvar_t;
static cvar_t gyro_mode = { "gyro_mode", "", 0, 0, NULL, "4" };
static cvar_t in_gyro_cfgver = { "in_gyro_cfgver", "", 0, 0, NULL, "1" };
static qboolean host_startup_script;
static void Cvar_SetQuick (cvar_t *v, const char *s)
{	/* as the engine: no change, no callback */
	if (!strcmp (v->string, s))
		return;
	snprintf (v->string, sizeof(v->string), "%s", s);
	v->value = (float)atof (s);
	v->integer = (int)v->value;
	if (v->callback)
		v->callback (v);
}
static void Cvar_SetValueQuick (cvar_t *v, float f)
{
	char buf[32];
	snprintf (buf, sizeof(buf), "%g", f);
	Cvar_SetQuick (v, buf);
}
static void Cvar_SetCallback (cvar_t *v, void (*f) (cvar_t *)) { v->callback = f; }
static void Con_Printf (const char *fmt, ...) { (void)fmt; }

/* name "value" lines, as Cvar_WriteVariables writes them */
static void exec_text (const char *text, const char **only, int n)
{
	char line[128], name[64], val[64];
	const char *p = text;
	int i;
	while (p && *p)
	{
		size_t len = strcspn (p, "\n");
		snprintf (line, sizeof(line), "%.*s", (int)len, p);
		p += len + (p[len] == '\n');
		if (sscanf (line, "%63s \"%63[^\"]\"", name, val) != 2)
			continue;
		for (i = 0; i < n; i++)
		{
			if (strcmp (name, only[i]))
				continue;
			Cvar_SetQuick (!strcmp (name, "gyro_mode") ? &gyro_mode : &in_gyro_cfgver, val);
		}
	}
}
static const char *all_vars[] = { "gyro_mode", "in_gyro_cfgver" };
static const char *config_text;	/* NULL: no config.cfg */
static void CFG_ReadCvars (const char **vars, int num_vars)
{
	exec_text (config_text, vars, num_vars);
}
"""

HARNESS_MIG = r"""
/* config.cfg (NULL = none), whether the startup script reaches it,
 * autoexec.cfg, then a console set after startup */
static const struct { const char *config; int exec_config; const char *autoexec, *later; } sc[] = {
	{ "gyro_mode \"2\"\nsensitivity \"3\"\n", 1, NULL, NULL },
	{ "gyro_mode \"3\"\n", 1, NULL, NULL },
	{ "gyro_mode \"0\"\n", 1, NULL, NULL },
	{ "gyro_mode \"1\"\n", 1, NULL, NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"2\"\n", 1, NULL, NULL },
	{ "gyro_mode \"3\"\nin_gyro_cfgver \"1\"\n", 1, NULL, NULL },
	{ "gyro_mode \"2\"\n", 1, "gyro_mode \"2\"\n", NULL },
	{ "gyro_mode \"3\"\n", 1, "gyro_mode \"3\"\n", NULL },
	{ NULL, 0, NULL, NULL },
	{ NULL, 0, "gyro_mode \"2\"\n", NULL },
	{ "gyro_mode \"2\"\n", 0, NULL, "gyro_mode \"2\"\n" },
	{ "gyro_mode \"2\"\n", 1, NULL, "gyro_mode \"3\"\n" },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"4\"\n", 1, NULL, NULL },
};
int main (int argc, char **argv)
{
	int i = atoi (argv[1]);
	(void)argc;
	/* Cvar_RegisterVariable */
	Cvar_SetQuick (&gyro_mode, gyro_mode.default_string);
	Cvar_SetQuick (&in_gyro_cfgver, in_gyro_cfgver.default_string);
	/* IN_Init, while host.c holds config.cfg open */
	config_text = sc[i].config;
	IN_GyroPeekConfig ();
	Cvar_SetCallback (&gyro_mode, IN_GyroModeChanged);
	/* hexen.rc: exec default.cfg, config.cfg, autoexec.cfg */
	host_startup_script = 1;
	if (sc[i].exec_config)
		exec_text (sc[i].config, all_vars, 2);
	exec_text (sc[i].autoexec, all_vars, 2);
	host_startup_script = 0;
	exec_text (sc[i].later, all_vars, 2);
	printf ("%s %s\n", gyro_mode.string, in_gyro_cfgver.string);
	return 0;
}
"""

# (what, final gyro_mode, final in_gyro_cfgver), one per sc[] row above
MIG_WANT = [
    ("old config, gyro_mode 2 (stick mode)", "4", "1"),
    ("old config, gyro_mode 3 (off while held)", "2", "1"),
    ("old config, gyro_mode 0", "0", "1"),
    ("old config, gyro_mode 1", "1", "1"),
    ("marked config, gyro_mode 2", "2", "1"),
    ("marked config (marker last), gyro_mode 3", "3", "1"),
    ("old config 2, autoexec.cfg sets 2", "2", "1"),
    ("old config 3, autoexec.cfg sets 3", "3", "1"),
    ("no config.cfg", "4", "1"),
    ("no config.cfg, autoexec.cfg sets 2", "2", "1"),
    ("old config 2 never exec'd at startup, console sets 2 later", "2", "1"),
    ("old config 2, console sets 3 later", "3", "1"),
    ("marked config, gyro_mode 4", "4", "1"),
]


def check_order(root, src, errors):
    if 'cvar_t	in_gyro_cfgver         = {"in_gyro_cfgver",         "1",   CVAR_ARCHIVE};' not in src:
        errors.append("in_gyro_cfgver must default to 1, archived, so every config written carries it")
    if ("\tCvar_RegisterVariable (&in_gyro_cfgver);\n\tIN_GyroPeekConfig ();\n"
            "\tCvar_SetCallback (&gyro_mode, IN_GyroModeChanged);\n") not in src:
        errors.append("IN_Init must register in_gyro_cfgver, peek, then set the gyro_mode callback")
    host = (root / "engine/hexen2/host.c").read_text()
    try:
        start = host.index("host_startup_script = true;")
        order = [host.index('CFG_OpenConfig ("config.cfg");'), host.index("IN_Init();"),
                 host.index("CFG_CloseConfig();"), start,
                 host.index("Cbuf_Execute ();", start),
                 host.index("host_startup_script = false;")]
    except ValueError:
        order = []
    if not order or order != sorted(order):
        errors.append("host.c must open config.cfg, IN_Init, close it, then run the startup "
                      "script with host_startup_script set")
    for rc in ("gamecode/res/h2/hexen.rc", "gamecode/res/portals/hexen.rc", "engine/h2shared/cmd.c"):
        t = (root / rc).read_text()
        a, b = t.find("exec config.cfg"), t.find("exec autoexec.cfg")
        if a < 0 or b < a:
            errors.append(f"{rc} must exec config.cfg before autoexec.cfg")


def run_migration(src, cc, workdir, tag, errors):
    parts = []
    for pat, what in ((r"static int\t\tgyro_mode_oldcfg = -1;\n", "gyro_mode_oldcfg"),
                      (r"/\* gyro_mode values;[^\n]*\*/\nenum \{.*?\n\};\n", "the gyro_mode enum"),
                      (r"static void IN_GyroPeekConfig \(void\)\n\{.*?\n\}\n", "IN_GyroPeekConfig"),
                      (r"static void IN_GyroModeChanged \(cvar_t \*var\)\n\{.*?\n\}\n", "IN_GyroModeChanged")):
        m = re.search(pat, src, re.S)
        if not m:
            errors.append(f"{what} not found")
            return
        parts.append(m.group(0))
    c = Path(workdir) / f"{tag}-mig.c"
    exe = Path(workdir) / f"{tag}-mig"
    c.write_text(PRELUDE_MIG + "\n".join(parts) + HARNESS_MIG)
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode != 0:
        errors.append("migration harness does not compile:\n" + r.stderr[-2000:])
        return
    for i, (what, mode, marker) in enumerate(MIG_WANT):
        got = subprocess.run([str(exe), str(i)], capture_output=True, text=True,
                             check=True).stdout.split()
        if got != [mode, marker]:
            errors.append(f"{what}: gyro_mode {got[0]} in_gyro_cfgver {got[1]}, "
                          f"want gyro_mode {mode} in_gyro_cfgver {marker}")


STICK = ("centred", "deflected on X", "deflected on Y", "exactly on the deadzone")

# what each mode does with the view this frame: 1 steer, 0 nothing, -1 reversed
def expected_sign(mode, held, stick):
    mode = int(mode)	# cvar .integer truncates, as Ironwail's (int)gyro_mode.value
    stick = stick in (1, 2)	# 3 is exactly on the deadzone: not past it
    if mode == 1:
        return 1 if held else 0
    if mode == 2:
        return 0 if held else 1
    if mode == 3:
        return -1 if held else 1
    if mode == 4:
        return 0 if stick else 1
    return 1	# 0, and anything out of range, as Ironwail's switch default


def extract(src, errors):
    parts = []
    m = re.search(r"/\* gyro_mode values;[^\n]*\*/\nenum \{.*?\n\};\n", src, re.S)
    if not m:
        errors.append("the gyro_mode enum (/* gyro_mode values; ... */ enum {...};) is missing")
    else:
        parts.append(m.group(0))
    gyro_state = re.search(r"#define GYRO_CAL_SAMPLES.*?\n(?:static [^\n]*\n)+", src, re.S)
    if not gyro_state:
        errors.append("the gyro state block (GYRO_CAL_SAMPLES and its statics) is missing")
    else:
        parts.insert(0, re.sub(r"static qboolean\t\tgp_has_gyro[^\n]*\n", "", gyro_state.group(0)))
    for name in (r"static int IN_GyroModeSign \([^)]*\)", r"static void IN_GyroMove \(void\)"):
        m = re.search(name + r"\n\{.*?\n\}\n", src, re.S)
        if not m:
            errors.append(f"{name} not found")
        else:
            parts.append(m.group(0))
    for name in ("IN_GyroActiveDown_f", "IN_GyroActiveUp_f"):
        m = re.search(r"static void " + name + r"\s+\(void\)[^\n]*\n", src)
        if not m:
            errors.append(f"{name} not found")
        else:
            parts.append(m.group(0))
    return "\n".join(parts)


def run_checks(src, cc, workdir, tag, root):
    errors = []
    check_order(root, src, errors)
    run_migration(src, cc, workdir, tag, errors)
    if 'cvar_t	gyro_mode              = {"gyro_mode",              "4",   CVAR_ARCHIVE};' not in src:
        errors.append("gyro_mode must default to 4 (stick suppresses), archived")
    for spelling in ("gyroactive", "gyroaction"):
        if f'Cmd_AddCommand ("+{spelling}", IN_GyroActiveDown_f);' not in src \
           or f'Cmd_AddCommand ("-{spelling}", IN_GyroActiveUp_f);' not in src:
            errors.append(f"+{spelling}/-{spelling} must drive the gyro button")
    body = extract(src, errors)
    if errors:
        return errors
    c = Path(workdir) / f"{tag}.c"
    exe = Path(workdir) / tag
    c.write_text(PRELUDE + body + HARNESS)
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-o", str(exe), str(c), "-lm"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return ["does not compile:\n" + r.stderr[-2000:]]
    out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout

    # the full turn: yaw follows the Y rate, pitch the X rate, 1 deg/s per unit
    deg = 180.0 / 3.14159265358979323846
    full_yaw = -0.3 * deg * 0.01
    full_pitch = 0.5 * deg * 0.01
    rows = 0
    for line in out.splitlines():
        swap, mode, held, stick, yaw, pitch = line.split()
        swap, mode, held, stick = int(swap), float(mode), int(held), int(stick)
        yaw, pitch = float(yaw), float(pitch)
        want = expected_sign(mode, held, stick)
        rows += 1
        what = f"gyro_mode {mode:g}, button {'held' if held else 'up'}, stick {STICK[stick]}" \
               + (", joy_swapmovelook 1" if swap else "")
        if abs(yaw - want * full_yaw) > 1e-4 or abs(pitch - want * full_pitch) > 1e-4:
            errors.append(f"{what}: turned yaw {yaw:+.4f} pitch {pitch:+.4f}, "
                          f"want yaw {want * full_yaw:+.4f} pitch {want * full_pitch:+.4f}")
    if rows != 2 * 8 * 2 * 4:
        errors.append(f"harness printed {rows} rows, want 128")
    return errors


MUTANTS = [
    ("default back to 2",
     '{"gyro_mode",              "4",', '{"gyro_mode",              "2",'),
    ("enables ignores the button",
     "case GYRO_BUTTON_ENABLES:\n\t\treturn button_held ? 1 : 0;",
     "case GYRO_BUTTON_ENABLES:\n\t\treturn 1;"),
    ("disables ignores the button",
     "case GYRO_BUTTON_DISABLES:\n\t\treturn button_held ? 0 : 1;",
     "case GYRO_BUTTON_DISABLES:\n\t\treturn 1;"),
    ("inverts disables instead (the old 3)",
     "return button_held ? -1 : 1;", "return button_held ? 0 : 1;"),
    ("inverts reverses yaw only",
     "\tpitchrate *= sign;\n", "\n"),
    ("inverts reverses pitch only",
     "\tyawrate   *= sign;\n", "\n"),
    ("stick mode ignores the stick",
     "return stick_deflected ? 0 : 1;", "return 1;"),
    ("stick mode still read at 2",
     "if (mode == GYRO_STICK_SUPPRESSES)\n", "if (mode == 2)\n"),
    ("enables and disables swapped in the enum",
     "\tGYRO_BUTTON_ENABLES,\n\tGYRO_BUTTON_DISABLES,\n",
     "\tGYRO_BUTTON_DISABLES,\n\tGYRO_BUTTON_ENABLES,\n"),
    ("out-of-range values turn gyro off",
     "\tdefault:\n\t\treturn 1;\n\t}\n}", "\tdefault:\n\t\treturn 0;\n\t}\n}"),
    ("stick mode always reads the right stick",
     "SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX;\n\t\tSDL_GamepadAxis ax_y",
     "SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_RIGHTX;\n\t\tSDL_GamepadAxis ax_y"),
    ("stick mode always reads the right stick's Y",
     "SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY;",
     "SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_RIGHTY;"),
    ("stick mode reads X twice",
     "SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY;",
     "SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX;"),
    ("stick on the deadzone counts as deflected",
     "stick_deflected = sqrtf(lx*lx + ly*ly) > joy_deadzone_look.value;",
     "stick_deflected = sqrtf(lx*lx + ly*ly) >= joy_deadzone_look.value;"),
    ("gyro_mode rounded instead of truncated",
     "\tmode = gyro_mode.integer;\n", "\tmode = (int)(gyro_mode.value + 0.5f);\n"),
    ("migration: config.cfg's own line is a no change",
     "\tCvar_SetQuick (&gyro_mode, gyro_mode.default_string);\n", ""),
    ("migration: marker left at 0",
     "\tCvar_SetQuick (&in_gyro_cfgver, in_gyro_cfgver.default_string);\n", ""),
    ("migration: remaps after startup",
     "\tif (!host_startup_script)\n", "\tif (0)\n"),
    ("migration: 2 and 3 swapped",
     "old == 2 ? GYRO_STICK_SUPPRESSES : GYRO_BUTTON_DISABLES",
     "old == 2 ? GYRO_BUTTON_DISABLES : GYRO_STICK_SUPPRESSES"),
    ("migration: old 3 left alone",
     " && (gyro_mode.integer == 2 || gyro_mode.integer == 3)", " && gyro_mode.integer == 2"),
    ("migration: remaps autoexec.cfg too",
     "\tgyro_mode_oldcfg = -1;\n\tCvar_SetValueQuick", "\tCvar_SetValueQuick"),
    ("migration: marker ignored",
     "in_gyro_cfgver.integer < 1 && ", ""),
    ("migration: marker defaults to 0",
     '{"in_gyro_cfgver",         "1",', '{"in_gyro_cfgver",         "0",'),
    ("migration: IN_Init never peeks",
     "\tIN_GyroPeekConfig ();\n", ""),
    ("+gyroaction dropped",
     'Cmd_AddCommand ("+gyroaction", IN_GyroActiveDown_f);', ""),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    args = ap.parse_args()
    root = Path(args.root)
    src = (root / SRC).read_text()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler (set CC)")

    with tempfile.TemporaryDirectory() as tmp:
        errors = run_checks(src, cc, tmp, "real", root)
        if errors:
            sys.exit("FAIL:\n  " + "\n  ".join(errors))
        # control: a change that means nothing must not be reported
        control = src.replace("return button_held ? 1 : 0;", "return button_held ? 1 : (0);")
        if control == src or run_checks(control, cc, tmp, "control", root):
            sys.exit("FAIL: the control mutation did not apply or was caught; the harness is broken")
        survived = []
        for i, (name, old, new) in enumerate(MUTANTS):
            if src.count(old) != 1:
                sys.exit(f"FAIL: mutation '{name}' no longer applies (its text is not in {SRC} exactly once); update the test")
            if not run_checks(src.replace(old, new), cc, tmp, f"m{i}", root):
                survived.append(name)
        if survived:
            sys.exit("FAIL: mutations not caught:\n  " + "\n  ".join(survived))
    print(f"PASS gyro_mode 0-3 are Ironwail's, 4 suppresses on the look stick and is "
          f"the default, an older config.cfg's 2/3 carry over once (#723); "
          f"{len(MUTANTS)} mutations caught")


if __name__ == "__main__":
    main()
