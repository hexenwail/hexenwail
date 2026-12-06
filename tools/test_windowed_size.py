#!/usr/bin/env python3
"""Leaving fullscreen comes back at the windowed size (GitHub #645).

vid_width / vid_height (mirrors of vid_config_glx / gly) are the windowed
request.  VID_AdoptWindowSize, VID_SyncCvars and VID_ToggleFullscreen used to
write the drawable over them whatever the window was doing, so a borderless
window put the desktop size there: `vid_fullscreen 0; vid_restart` (on GL and
under -gpu, which adopts through the same VID_AdoptWindowSize) and config.cfg
then came back desktop-sized.  Measured on master under Xvfb + openbox:
windowed 640x480, `vid_fullscreen 1; vid_restart`, `vid_fullscreen 0;
vid_restart` lands on "mode 0: 800 x 600 windowed" with vid_width 800 (the
screen); the fix lands on 640 x 480 with vid_width 640.

The windowed-only rule lives in VID_RequestSize, and VID_WriteSizeCvars is
the one writer.  This lifts both verbatim from engine/h2shared/gl_vidsdl.c,
runs them against a model of the window (fake SDL flags, a mode list, a
restart that resolves the request to a mode the way VID_Restart_f does), and
pins that the three adopt sites go through the writer.  Planted bugs must
fail; `--no-mutants` skips them.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
VIDSDL = "engine/h2shared/gl_vidsdl.c"
LINT = ".github/workflows/lint.yml"


def compiler():
    for c in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if c and shutil.which(c):
            return c
    return None


def function(text, signature):
    a = text.find(signature)
    if a < 0:
        return None
    b = text.find("\n}\n", a)
    if b < 0:
        return None
    return text[a:b + 3]


def squash(s):
    return re.sub(r"\s+", "", s)


HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef struct { int width, height; } vmode_t;
typedef struct { const char *name; float value; } cvar_t;
typedef struct SDL_Window SDL_Window;
#define SDL_WINDOW_FULLSCREEN 0x1u
static unsigned	win_flags;
static SDL_Window	*window;
static unsigned SDL_GetWindowFlags (SDL_Window *w) { (void)w; return win_flags; }
static int	WRWidth, WRHeight;
static int	vid_modenum = -1;
static vmode_t	modes[] = { {640, 480}, {800, 600}, {1024, 768}, {1920, 1080} };
static vmode_t	*modelist = modes;
static cvar_t	vid_config_glx = {"vid_config_glx", 640}, vid_config_gly = {"vid_config_gly", 480};
static void Cvar_SetValueQuick (cvar_t *v, float f) { v->value = f; }

/*@LIFTED@*/

#define DESK_W 1920
#define DESK_H 1080
static int	failures;

/* What VID_SetMode does to the window, then adopts: fscr 0 windowed (at
 * `dpi` x the mode on a HiDPI desktop), 1 borderless (the desktop), 2
 * exclusive (the mode, or the desktop when the display lacks it). */
static void set_mode (int m, int fscr, int dpi, int display_has_mode)
{
	vid_modenum = m;
	win_flags = fscr ? SDL_WINDOW_FULLSCREEN : 0;
	if (fscr == 1 || (fscr == 2 && !display_has_mode))
	{
		WRWidth = DESK_W;
		WRHeight = DESK_H;
	}
	else
	{
		WRWidth = modelist[m].width * dpi;
		WRHeight = modelist[m].height * dpi;
	}
	VID_WriteSizeCvars ();
}

/* VID_Restart_f: the request (vid_width / vid_height) picks the mode. */
static void restart (int fscr)
{
	int i;
	for (i = 0; i < (int)(sizeof(modes) / sizeof(modes[0])); i++)
		if (modes[i].width == (int)vid_config_glx.value &&
		    modes[i].height == (int)vid_config_gly.value)
		{
			set_mode (i, fscr, 1, 1);
			return;
		}
	printf ("restart: %gx%g is no mode\n", vid_config_glx.value, vid_config_gly.value);
	failures++;
}

/* VID_ToggleFullscreen: same mode, the window changes under it. */
static void toggle (int to_fscr)
{
	win_flags = to_fscr ? SDL_WINDOW_FULLSCREEN : 0;
	WRWidth = to_fscr ? DESK_W : modelist[vid_modenum].width;
	WRHeight = to_fscr ? DESK_H : modelist[vid_modenum].height;
	VID_WriteSizeCvars ();
}

static void expect (const char *what, int w, int h)
{
	if ((int)vid_config_glx.value != w || (int)vid_config_gly.value != h)
	{
		printf ("%s: vid_width/vid_height %gx%g, want %dx%d\n", what,
			vid_config_glx.value, vid_config_gly.value, w, h);
		failures++;
	}
}

static void expect_window (const char *what, int w, int h)
{
	if (WRWidth != w || WRHeight != h)
	{
		printf ("%s: window %dx%d, want %dx%d\n", what, WRWidth, WRHeight, w, h);
		failures++;
	}
}

int main (void)
{
	/* the issue: windowed 640x480, borderless and back through vid_restart */
	set_mode (0, 0, 1, 1);
	expect ("windowed 640x480", 640, 480);
	restart (1);
	expect ("borderless from 640x480", 640, 480);
	expect_window ("borderless from 640x480", DESK_W, DESK_H);
	restart (0);
	expect ("windowed again", 640, 480);
	expect_window ("windowed again", 640, 480);

	/* the same through the menu's instant toggle (config.cfg is written
	 * from the cvars, so quitting while borderless must not save 1920) */
	set_mode (1, 0, 1, 1);
	toggle (1);
	expect ("toggled borderless from 800x600", 800, 600);
	toggle (0);
	expect ("toggled back", 800, 600);
	expect_window ("toggled back", 800, 600);

	/* exclusive at a mode the display has: the mode */
	set_mode (2, 2, 1, 1);
	expect ("exclusive 1024x768", 1024, 768);
	/* exclusive that fell back to borderless: still the request */
	set_mode (2, 2, 1, 0);
	expect ("exclusive fell back to the desktop", 1024, 768);
	restart (0);
	expect_window ("windowed after the fallback", 1024, 768);

	/* windowed adopts what the window got, as before: HiDPI's drawable */
	set_mode (0, 0, 2, 1);
	expect ("windowed on a 2x HiDPI desktop", 1280, 960);

	printf ("%s\n", failures ? "BAD" : "GOOD");
	return 0;
}
'''


def behaviour(src, cc):
    errs = []
    lifted = []
    for sig in ("static void VID_RequestSize (", "static void VID_WriteSizeCvars (void)"):
        f = function(src, sig)
        if not f:
            return ["%s: cannot find %r" % (VIDSDL, sig)]
        lifted.append(f)
    prog = HARNESS.replace("/*@LIFTED@*/", "\n".join(lifted))
    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "winsize.c"
        exe = Path(work) / "winsize"
        c.write_text(prog)
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Wno-unused-function",
                            "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            return ["the lifted size bookkeeping no longer compiles against the model:\n" + r.stderr[-2000:]]
        out = subprocess.run([str(exe)], capture_output=True, text=True).stdout
    if not out.rstrip().endswith("GOOD"):
        errs.extend("model: " + ln for ln in out.splitlines() if ln and ln != "BAD")
        if not errs:
            errs.append("model: no verdict")
    return errs


def source_checks(t):
    errs = []
    src = t[VIDSDL]
    for name in ("VID_AdoptWindowSize", "VID_SyncCvars", "VID_ToggleFullscreen"):
        m = re.search(r"^(?:static\s+)?void\s+%s\s*\([^)]*\)\s*\n\{" % name, src, re.M)
        body = function(src, m.group(0)) if m else None
        if not body:
            errs.append("%s: cannot find %s" % (VIDSDL, name))
            continue
        if "VID_WriteSizeCvars();" not in squash(body):
            errs.append("%s must write the size through VID_WriteSizeCvars (#645)" % name)
        if re.search(r"&vid_config_gl[xy]|&vid_width\b|&vid_height\b", body):
            errs.append("%s writes the size cvars itself, so a fullscreen drawable can land in the "
                        "windowed request again (#645)" % name)
    # Outside the browser's canvas sync (the page owns the canvas and its
    # fullscreen; there is no SDL fullscreen window there), nothing writes the
    # drawable into the request.
    web = function(src, "EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas (") or ""
    rest = src.replace(web, "")
    if re.search(r"Cvar_SetValueQuick\s*\(\s*&vid_config_gl[xy]\s*,\s*WR(Width|Height)\s*\)", rest):
        errs.append("%s: a write of WRWidth/WRHeight into vid_config_glx/gly bypasses "
                    "VID_WriteSizeCvars (#645)" % VIDSDL)
    if "python3 tools/test_windowed_size.py" not in t[LINT]:
        errs.append("%s does not run tools/test_windowed_size.py" % LINT)
    return errs


def run(t, cc):
    return source_checks(t) + behaviour(t[VIDSDL], cc)


MUTANTS = [
    ("fullscreen adopts the drawable", VIDSDL,
     "\t\t*out_w = mode_w;\n\t\t*out_h = mode_h;", "\t\t*out_w = drawable_w;\n\t\t*out_h = drawable_h;"),
    ("windowed ignores the drawable", VIDSDL,
     "\t\t*out_w = drawable_w;\n\t\t*out_h = drawable_h;", "\t\t*out_w = mode_w;\n\t\t*out_h = mode_h;"),
    ("height from the drawable in fullscreen", VIDSDL,
     "\t\t*out_h = mode_h;", "\t\t*out_h = drawable_h;"),
    ("the fullscreen flag inverted", VIDSDL,
     "VID_RequestSize ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,",
     "VID_RequestSize ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) == 0,"),
    ("always windowed", VIDSDL,
     "VID_RequestSize ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,",
     "VID_RequestSize (false,"),
    ("adopt writes the drawable again", VIDSDL,
     "\tmodestate = (is_fullscreen) ? MS_FULLDIB : MS_WINDOWED;\n\tVID_WriteSizeCvars ();",
     "\tmodestate = (is_fullscreen) ? MS_FULLDIB : MS_WINDOWED;\n"
     "\tCvar_SetValueQuick (&vid_config_glx, WRWidth);\n\tCvar_SetValueQuick (&vid_config_gly, WRHeight);"),
    ("sync writes the drawable again", VIDSDL,
     "\tvid_internal_change = true;\n\tVID_WriteSizeCvars ();",
     "\tvid_internal_change = true;\n"
     "\tCvar_SetValueQuick (&vid_config_glx, WRWidth);\n\tCvar_SetValueQuick (&vid_config_gly, WRHeight);"),
    ("toggle writes the drawable again", VIDSDL,
     "\t\tVID_RecalcInterfaceSize ();\n\t\tVID_WriteSizeCvars ();\n\t\tCvar_SetValueQuick(&vid_config_fscr, vid_menu_fs);",
     "\t\tVID_RecalcInterfaceSize ();\n\t\tCvar_SetValueQuick (&vid_config_glx, WRWidth);\n"
     "\t\tCvar_SetValueQuick (&vid_config_gly, WRHeight);\n\t\tCvar_SetValueQuick(&vid_config_fscr, vid_menu_fs);"),
    ("lint.yml does not run it", LINT, "python3 tools/test_windowed_size.py", "true"),
]


def mutants(t, cc):
    errs = []
    for name, rel, old, new in MUTANTS:
        if old not in t[rel]:
            errs.append("self-test: mutant \"%s\" cannot find its text in %s" % (name, rel))
            continue
        m = dict(t)
        m[rel] = t[rel].replace(old, new, 1)
        if not run(m, cc):
            errs.append("self-test: mutant \"%s\" passed; the checks miss it" % name)
    return errs


def main():
    cc = compiler()
    if not cc:
        print("FAIL: no C compiler")
        return 1
    t = {rel: (ROOT / rel).read_text(errors="replace") for rel in (VIDSDL, LINT)}
    errs = run(t, cc)
    if not errs and "--no-mutants" not in sys.argv:
        errs = mutants(t, cc)
    for e in errs:
        print("FAIL:", e)
    if errs:
        return 1
    print("test_windowed_size: OK (size bookkeeping modelled through borderless, exclusive, toggle and "
          "HiDPI; adopt sites pinned; %d mutants caught)" % (0 if "--no-mutants" in sys.argv else len(MUTANTS)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
