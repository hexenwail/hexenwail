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

This drives the Rust input client against scripted SDL samples (a gyro reporting a
fixed rate, a look stick that is or is not deflected), then for every mode
in -1, 0, 1, 2, 2.5, 3, 4, 5, button held or not, and the stick centred,
deflected on X, deflected on Y, or exactly on the deadzone (not past it),
checks both normal and zoomed turns: the scaled amount, nothing, or the
scaled amount reversed on both axes.  Also checks the default is 4, both
button spellings reach the same handlers, and joy_swapmovelook moves the
stick mode to the left stick.

It also compiles the real IN_GyroPeekConfig, IN_GyroNewGame and
IN_GyroModeChanged, which carry an old config.cfg over (2 -> 4, 3 -> 2,
only when config.cfg lacks the in_gyro_cfgver marker), with the real
CFG_ReadCvars out of cfgfile.c reading a config.cfg held in memory, and
replays the engine's order against a stub cvar system: peek at init, exec
config.cfg, exec autoexec.cfg, a later console set, then optionally a
gamedir switch (peek the new config.cfg, exec it and the mod's
autoexec.cfg).  Cases: old, marked and absent configs; unquoted and
repeated gyro_mode lines (the last wins, as exec); autoexec and console
sets, which are never remapped; switches to an old, a marked and no
config.cfg; and the marker always ends at 1 so the next write carries it.
Source checks pin the order the migration relies on: IN_Init peeks between
CFG_OpenConfig and CFG_CloseConfig, the startup scripts exec config.cfg
before autoexec.cfg, and a gamedir switch (the Rust FS_Gamedir through
QuakeFS_TargetClientReinit, and the C original) calls IN_GyroNewGame
before queueing the startup script.

Needs python3, cargo and a C compiler.

  python3 tools/test_gyro_mode.py
  python3 tools/test_gyro_mode.py --root DIR   # another tree
"""
from pathlib import Path
import argparse
import re
import subprocess
import sys
import tempfile

from input_harness import compile_input
CFG = "engine/h2shared/cfgfile.c"
FILES = [CFG, "engine/hexen2/host.c", "engine/h2shared/cmd.c",
         "gamecode/res/h2/hexen.rc", "gamecode/res/portals/hexen.rc",
         "engine/rust/src/quakefs.rs", "engine/rust/quakefs_target.c",
         "engine/h2shared/quakefs.c"]

HARNESS = r'''
#include "input_fixture.h"
static const float modes[] = { -1, 0, 1, 2, 2.5f, 3, 4, 5 };
int main (void)
{
	int m, held, stick, swap, zoomed;
	start_pad ();
	gyro_data[0] = 0.5f;
	gyro_data[1] = 0.3f;
	gyro_data[2] = 0.7f;
	host_frametime = 0.01;
	joy_always_active.integer = 1;
	joy_deadzone_look.value = 0.25f;
	joy_sensitivity_yaw.value = joy_sensitivity_pitch.value = 0;
	gyro_yawsensitivity.value = gyro_pitchsensitivity.value = 1;
	for (zoomed = 0; zoomed <= 1; zoomed++)
	for (swap = 0; swap <= 1; swap++)
	for (m = 0; m < (int)(sizeof(modes) / sizeof(modes[0])); m++)
	for (held = 0; held <= 1; held++)
	for (stick = 0; stick <= 3; stick++)
	{
		zoom_scale = zoomed ? 0.5f : 1;
		Cvar_SetValueQuick (&gyro_mode, modes[m]);
		joy_swapmovelook.integer = swap;
		if (swap)
			command (held ? "+gyroaction" : "-gyroaction");
		else
			command (held ? "+gyroactive" : "-gyroactive");
		axes[0] = axes[1] = axes[2] = axes[3] = 0;
		/* the look stick is the right one unless swapped; 1 deflects X,
		 * 2 deflects Y, 3 sits exactly on the deadzone (not past it) */
		if (stick == 1)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX] = 29000;
		else if (stick == 2)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY] = -29000;
		else if (stick == 3)
			axes[swap ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX] = 8192;
		cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
		move ();
		printf ("%d %d %g %d %d %.6f %.6f\n", zoomed, swap, modes[m], held, stick,
			cl.viewangles[YAW], cl.viewangles[PITCH]);
	}
	return 0;
}
'''

PRELUDE_MIG = r"""
#define REAL_CONFIG
#include "input_fixture.h"
char *va (const char *fmt, ...)
{
	static char b[1024];
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (b, sizeof(b), fmt, ap);
	va_end (ap);
	return b;
}

/* the real CFG_ReadCvars runs on a file in memory: the gamedir's config.cfg */
static const char *config_text;	/* NULL: no config.cfg on the searchpath */
static fshandle_t cfg_fh, *cfg_file;
char *FS_fgets (char *s, int size, fshandle_t *fh)
{
	int n = 0;
	if (!config_text[fh->pos])
		return NULL;
	while (n < size - 1 && config_text[fh->pos])
	{
		s[n++] = config_text[fh->pos++];
		if (s[n - 1] == '\n')
			break;
	}
	s[n] = 0;
	return s;
}
int FS_feof (fshandle_t *fh) { return !config_text[fh->pos]; }
int FS_ferror (fshandle_t *fh) { (void)fh; return 0; }
void FS_rewind (fshandle_t *fh) { fh->pos = 0; }
int CFG_OpenConfig (const char *name)
{
	(void)name;
	cfg_fh.pos = 0;
	cfg_file = config_text ? &cfg_fh : NULL;
	return cfg_file ? 0 : -1;
}
void CFG_CloseConfig (void) { cfg_file = NULL; }

/* exec: each line's first token is the command, the value is quoted or one
 * plain token, and a later line overrides an earlier one */
static void exec_text (const char *text)
{
	char line[128], name[64], val[64];
	const char *p = text;
	while (p && *p)
	{
		size_t len = strcspn (p, "\n");
		snprintf (line, sizeof(line), "%.*s", (int)len, p);
		p += len + (p[len] == '\n');
		if (sscanf (line, "%63s \"%63[^\"]\"", name, val) != 2
		 && sscanf (line, "%63s %63[^ \";/]", name, val) != 2)
			continue;
		Cvar_Set (name, val);
	}
}
"""

HARNESS_MIG = r"""
#define NOCFG ((const char *)0)
/* config.cfg (NOCFG = none), whether the startup script reaches it,
 * autoexec.cfg, a console set after startup; then optionally a gamedir
 * switch: the new searchpath's config.cfg and autoexec.cfg */
static const struct {
	const char *config; int exec_config; const char *autoexec, *later;
	int sw; const char *sw_config, *sw_autoexec;
} sc[] = {
	{ "gyro_mode \"2\"\nsensitivity \"3\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"3\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"0\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"1\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"2\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"3\"\nin_gyro_cfgver \"1\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"2\"\n", 1, "gyro_mode \"2\"\n", NULL, 0, NULL, NULL },
	{ "gyro_mode \"3\"\n", 1, "gyro_mode \"3\"\n", NULL, 0, NULL, NULL },
	{ NOCFG, 0, NULL, NULL, 0, NULL, NULL },
	{ NOCFG, 0, "gyro_mode \"2\"\n", NULL, 0, NULL, NULL },
	{ "gyro_mode \"2\"\n", 1, NULL, "gyro_mode \"3\"\n", 0, NULL, NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"4\"\n", 1, NULL, NULL, 0, NULL, NULL },
	/* hand edits: unquoted, and two lines (the last wins, as exec) */
	{ "gyro_mode 2\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"3\"\ngyro_mode \"2\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode \"2\"\ngyro_mode \"3\"\n", 1, NULL, NULL, 0, NULL, NULL },
	{ "gyro_mode 2 // stick\n", 1, NULL, NULL, 0, NULL, NULL },
	/* gamedir switch: marked data1 config, old mod config.cfg */
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"4\"\n", 1, NULL, NULL,
	  1, "gyro_mode \"2\"\n", NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"1\"\n", 1, NULL, NULL,
	  1, "gyro_mode \"3\"\n", NULL },
	/* switch to a mod whose config.cfg is marked */
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"4\"\n", 1, NULL, NULL,
	  1, "in_gyro_cfgver \"1\"\ngyro_mode \"2\"\n", NULL },
	/* switch with no config.cfg anywhere: memory is kept */
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"1\"\n", 1, NULL, NULL,
	  1, NOCFG, NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"2\"\n", 1, NULL, NULL,
	  1, NOCFG, NULL },
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"3\"\n", 1, NULL, NULL,
	  1, "sensitivity \"3\"\n", "gyro_mode \"3\"\n" },
	/* switch, old mod config, the mod's autoexec.cfg sets 2 */
	{ "in_gyro_cfgver \"1\"\ngyro_mode \"4\"\n", 1, NULL, NULL,
	  1, "gyro_mode \"2\"\n", "gyro_mode \"2\"\n" },
	/* old data1 config migrated at boot, then a switch to an old mod */
	{ "gyro_mode \"3\"\n", 1, NULL, NULL, 1, "gyro_mode \"2\"\n", NULL },
	/* boot's config.cfg never exec'd (its remap left pending), then a
	 * switch to an old config.cfg 2 */
	{ "gyro_mode \"2\"\n", 0, NULL, NULL, 1, "gyro_mode \"2\"\n", NULL },
};
int main (int argc, char **argv)
{
	int i = atoi (argv[1]);
	(void)argc;
	/* IN_Init, while host.c holds config.cfg open */
	config_text = sc[i].config;
	CFG_OpenConfig ("config.cfg");
	IN_Init ();
	CFG_CloseConfig ();
	/* hexen.rc: exec default.cfg, config.cfg, autoexec.cfg */
	if (sc[i].exec_config)
		exec_text (sc[i].config);
	exec_text (sc[i].autoexec);
	exec_text (sc[i].later);
	if (sc[i].sw)
	{	/* FS_Gamedir: searchpath changed, client reinit, then the script */
		config_text = sc[i].sw_config;
		IN_GyroNewGame ();
		exec_text (sc[i].sw_config);
		exec_text (sc[i].sw_autoexec);
	}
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
    ("old config 2, console sets 3 later", "3", "1"),
    ("marked config, gyro_mode 4", "4", "1"),
    ("old config, unquoted gyro_mode 2", "4", "1"),
    ("old config, gyro_mode 3 then 2 (exec ends on 2)", "4", "1"),
    ("old config, gyro_mode 2 then 3 (exec ends on 3)", "2", "1"),
    ("old config, gyro_mode 2 with a trailing comment (not peeked)", "2", "1"),
    ("game switch to a mod with an old config, gyro_mode 2", "4", "1"),
    ("game switch to a mod with an old config, gyro_mode 3", "2", "1"),
    ("game switch to a mod with a marked config, gyro_mode 2", "2", "1"),
    ("game switch with no config.cfg keeps gyro_mode 1", "1", "1"),
    ("game switch with no config.cfg keeps marked mode 2", "2", "1"),
    ("config without gyro_mode leaves the mod's autoexec mode 3 alone", "3", "1"),
    ("game switch, old mod config 2, mod autoexec.cfg sets 2", "2", "1"),
    ("old config 3 at boot, then game switch to an old config 2", "4", "1"),
    ("boot config never exec'd, then game switch to an old config 2", "4", "1"),
]


def check_order(texts, errors):
    host = texts["engine/hexen2/host.c"]
    try:
        order = [host.index('CFG_OpenConfig ("config.cfg");'), host.index("IN_Init();"),
                 host.index("CFG_CloseConfig();"), host.index("Cbuf_InsertText (Cmd_StartupScript ());")]
    except ValueError:
        order = []
    if not order or order != sorted(order):
        errors.append("host.c must open config.cfg, IN_Init, close it, then run the startup script")
    for rc in ("gamecode/res/h2/hexen.rc", "gamecode/res/portals/hexen.rc", "engine/h2shared/cmd.c"):
        t = texts[rc]
        a, b = t.find("exec config.cfg"), t.find("exec autoexec.cfg")
        if a < 0 or b < a:
            errors.append(f"{rc} must exec config.cfg before autoexec.cfg")
    # a gamedir switch peeks the new config.cfg before queueing the script:
    # the Rust FS_Gamedir calls the client-reinit hook first, and the hook
    # (and the C original it mirrors) ends with IN_GyroNewGame
    rs = texts["engine/rust/src/quakefs.rs"]
    a = rs.find("QuakeFS_TargetClientReinit", rs.index('unsafe extern "C" fn Host_Game_f()'))
    b = rs.find("    Cbuf_AddText(QuakeFS_TargetStartupScript());\n")
    if a < 0 or b < a:
        errors.append("quakefs.rs FS_Gamedir must reinit the client before queueing the startup script")
    shim = texts["engine/rust/quakefs_target.c"]
    m = re.search(r"void QuakeFS_TargetClientReinit \(void\)\n\{.*?\n\}\n", shim, re.S)
    if not m or "\t\tIN_GyroNewGame ();\n" not in m.group(0):
        errors.append("QuakeFS_TargetClientReinit must call IN_GyroNewGame for a client")
    if "\t\t\tIN_GyroNewGame ();\n" not in texts["engine/h2shared/quakefs.c"]:
        errors.append("quakefs.c's Host_Game_f must call IN_GyroNewGame, as the shim does")


def run_migration(texts, root, workdir, errors):
    reader = re.search(r"void CFG_ReadCvars \([^)]*\)\n\{.*?\n\}\n", texts[CFG], re.S)
    exe = compile_input(workdir, PRELUDE_MIG + reader.group(0) + HARNESS_MIG, "migration", root)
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


def run_checks(texts, root, workdir):
    errors = []
    check_order(texts, errors)
    run_migration(texts, root, workdir, errors)
    exe = compile_input(workdir, HARNESS, root=root)
    out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout

    # the full turn: yaw follows the Y rate, pitch the X rate, 1 deg/s per unit
    deg = 180.0 / 3.14159265358979323846
    full_yaw = -0.3 * deg * 0.01
    full_pitch = 0.5 * deg * 0.01
    rows = 0
    for line in out.splitlines():
        zoomed, swap, mode, held, stick, yaw, pitch = line.split()
        swap, mode, held, stick = int(swap), float(mode), int(held), int(stick)
        yaw, pitch = float(yaw), float(pitch)
        want = expected_sign(mode, held, stick) * (0.5 if int(zoomed) else 1.0)
        rows += 1
        what = f"zoom {zoomed}, gyro_mode {mode:g}, button {'held' if held else 'up'}, stick {STICK[stick]}" \
               + (", joy_swapmovelook 1" if swap else "")
        if abs(yaw - want * full_yaw) > 1e-4 or abs(pitch - want * full_pitch) > 1e-4:
            errors.append(f"{what}: turned yaw {yaw:+.4f} pitch {pitch:+.4f}, "
                          f"want yaw {want * full_yaw:+.4f} pitch {want * full_pitch:+.4f}")
    if rows != 2 * 2 * 8 * 2 * 4:
        errors.append(f"harness printed {rows} rows, want 256")
    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    args = ap.parse_args()
    root = Path(args.root)
    texts = {f: (root / f).read_text() for f in FILES}
    with tempfile.TemporaryDirectory() as tmp:
        errors = run_checks(texts, root, tmp)
        if errors:
            sys.exit("FAIL:\n  " + "\n  ".join(errors))
    print(f"PASS gyro_mode 0-3 are Ironwail's, 4 suppresses on the look stick and is "
          "the default, an older config.cfg's 2/3 carry over once (#723)")


if __name__ == "__main__":
    main()
