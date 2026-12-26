#!/usr/bin/env python3
"""The window's pixel size is re-read when it changes (GitHub #1258), and a
window the player drags is resizable and, under vid_saveresize, saved (#1270).

Under Wayland at a fractional scale the compositor applies fullscreen and the
scale after VID_SetMode's SDL_SyncWindow has returned.  The size the engine
adopted at mode set was then the windowed request times the scale (2113x1320
for 1920x1200 at 110%), and nothing read it again: GL drew a 2113x1320 frame
into a 1920x1200 surface and lost its top and right, and -gpu rendered 21%
more pixels than it showed.

The fix is Ironwail's: the SDL size event sets vid.resized, and
GL_BeginRendering adopts the new drawable before the frame.  GL, GLES and
-gpu all start their frame there.

This lifts VID_AdoptResize out of engine/h2shared/gl_vidsdl.c, compiles it
against a fake SDL and engine, and checks:

  * a changed pixel size becomes WRWidth/WRHeight and vid.*, the console
    width is recomputed from that size, and the refdef is recomputed;
  * an unchanged size, a minimised (0x0) window, no window, no mode yet and a
    mode set in progress change nothing;
  * vid.resized is consumed in every case;

For #1270, with VID_SaveResize, VID_WriteSizeCvars, VID_RequestSize and
VID_ConBasis lifted alongside:

  * vid_saveresize 0: a drag writes no mode cvar and moves no mode, and a
    later VID_WriteSizeCvars (vid_unlock, a failed vid_restart) writes the
    size the mode set came out at, not the dragged one;
  * vid_saveresize 1, windowed: the dragged size lands in vid_width /
    vid_height (as an engine-made change, so no "vid_restart" reminder), the
    mode follows it when the mode list can hold it, and it does so before the
    console is refitted; fullscreen writes nothing (#645);
  * the console is fitted to the window as it stands while windowed, to the
    mode while fullscreen or with no window, and always to the mode in the
    browser (-D__EMSCRIPTEN__ build of the same harness);

and, from the source:

  * in_sdl.c's event loop sets vid.resized for RESIZED, PIXEL_SIZE_CHANGED
    and DISPLAY_SCALE_CHANGED;
  * GL_BeginRendering adopts the resize before it reads WRWidth/WRHeight and
    before the -gpu branch returns;
  * viddef_t carries the flag;
  * the window is created SDL_WINDOW_RESIZABLE with a 320x240 floor, both
    outside the browser only; vid_saveresize is "0", CVAR_ARCHIVE, registered;
  * every path that adopts a size at mode set (VID_AdoptWindowSize, the
    fullscreen toggle, the browser canvas) records it for VID_WriteSizeCvars.

The checks then run on mutants that must fail (`--no-mutants` skips them).
Stock python3 and a C compiler; extended.yml.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
VIDSDL = "engine/h2shared/gl_vidsdl.c"
INSDL = "engine/h2shared/in_sdl.c"
VIDH = "engine/h2shared/vid.h"

HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define SDL_WINDOW_FULLSCREEN 0x1u
typedef struct SDL_Window SDL_Window;
typedef struct { const char *name; float value; int integer; } cvar_t;
typedef struct { int width, height; } vmode_t;
static struct { int width, height, conwidth, conheight, recalc_refdef, resized; } vid;
static SDL_Window *window;
static int vid_modenum, in_mode_set, WRWidth, WRHeight;
static int vid_adopted_w, vid_adopted_h;
static qboolean vid_internal_change;
static vmode_t modes[4];
static vmode_t *modelist = modes;
static cvar_t vid_saveresize = {"vid_saveresize"}, vid_mode = {"vid_mode"},
	vid_config_glx = {"vid_config_glx"}, vid_config_gly = {"vid_config_gly"};
static int fake_w, fake_h, fake_lw, fake_lh, fake_lok;
static unsigned fake_flags;
static int fake_modeforsize;
static int recalc_calls, conwidth_calls, conwidth_mode, conwidth_saw_w, conwidth_saw_h;
static int cvar_writes, cvar_external_writes;
static int SDL_GetWindowSizeInPixels (SDL_Window *w, int *pw, int *ph)
{ (void)w; *pw = fake_w; *ph = fake_h; return 1; }
static int SDL_GetWindowSize (SDL_Window *w, int *pw, int *ph)
{ (void)w; *pw = fake_lw; *ph = fake_lh; return fake_lok; }
static unsigned SDL_GetWindowFlags (SDL_Window *w) { (void)w; return fake_flags; }
static void Con_DPrintf (const char *fmt, ...) { (void)fmt; }
static void VID_RecalcInterfaceSize (void) { recalc_calls++; }
static void VID_ConWidth (int m)
{ conwidth_calls++; conwidth_mode = m; conwidth_saw_w = vid.width; conwidth_saw_h = vid.height; }
static int VID_ModeForSize (int w, int h)
{ if (fake_modeforsize >= 0) { modes[fake_modeforsize].width = w; modes[fake_modeforsize].height = h; }
  return fake_modeforsize; }
static void Cvar_SetValueQuick (cvar_t *v, float f)
{ v->value = f; v->integer = (int)f; cvar_writes++; if (!vid_internal_change) cvar_external_writes++; }
/* #1279's fullscreen re-read; tools/test_vid_fullscreen_adopt.py covers it */
static void VID_AdoptFullscreen (void) { }

@@BODY@@

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void setup (int ww, int wh, int fw, int fh)
{
	memset (&vid, 0, sizeof vid);
	window = (SDL_Window *)&vid;
	vid_modenum = 1; in_mode_set = 0;
	modes[0].width = 640; modes[0].height = 480;
	modes[1].width = 800; modes[1].height = 600;
	modes[2].width = 1024; modes[2].height = 768;
	modes[3].width = 0; modes[3].height = 0;
	WRWidth = ww; WRHeight = wh;
	vid_adopted_w = ww; vid_adopted_h = wh;
	vid.width = vid.conwidth = 512; vid.height = vid.conheight = 320;
	vid.resized = 1;
	fake_w = fw; fake_h = fh;
	fake_lw = fw; fake_lh = fh; fake_lok = 1;
	fake_flags = 0;
	fake_modeforsize = 3;
	vid_internal_change = false;
	vid_saveresize.integer = 0; vid_saveresize.value = 0;
	vid_mode.integer = 1; vid_mode.value = 1;
	vid_config_glx.integer = 800; vid_config_gly.integer = 600;
	cvar_writes = cvar_external_writes = 0;
	recalc_calls = conwidth_calls = 0;
	conwidth_mode = conwidth_saw_w = conwidth_saw_h = -1;
}

static void unchanged (const char *what)
{
	CHECK (WRWidth == 2113 && WRHeight == 1320, "%s: WR became %dx%d", what, WRWidth, WRHeight);
	CHECK (vid.width == 512 && vid.height == 320, "%s: vid became %dx%d", what, vid.width, vid.height);
	CHECK (!vid.recalc_refdef, "%s: refdef recalc requested", what);
	CHECK (!conwidth_calls && !recalc_calls, "%s: console size recomputed", what);
	CHECK (!vid.resized, "%s: vid.resized left set", what);
}

static void saveresize_on (void) { vid_saveresize.integer = 1; vid_saveresize.value = 1; }

int main (void)
{
	int bw, bh;

	/* the #1258 case: 1920x1200 at 110%, before and after fullscreen */
	setup (2113, 1320, 1920, 1200);
	fake_flags = SDL_WINDOW_FULLSCREEN;
	VID_AdoptResize ();
	CHECK (WRWidth == 1920 && WRHeight == 1200, "resize: WR %dx%d, expected 1920x1200", WRWidth, WRHeight);
	CHECK (vid.recalc_refdef, "resize: refdef not recomputed");
	CHECK (!vid.resized, "resize: vid.resized left set");
	CHECK (recalc_calls == 1, "resize: VID_RecalcInterfaceSize ran %d times", recalc_calls);
	CHECK (conwidth_calls == 1 && conwidth_mode == 1, "resize: VID_ConWidth %d calls, mode %d",
	       conwidth_calls, conwidth_mode);
	CHECK (conwidth_saw_w == 1920 && conwidth_saw_h == 1200,
	       "resize: VID_ConWidth started from %dx%d, not the new drawable", conwidth_saw_w, conwidth_saw_h);
	CHECK (vid.conwidth == 1920 && vid.conheight == 1200, "resize: console %dx%d", vid.conwidth, vid.conheight);

	setup (2113, 1320, 2113, 1320);
	VID_AdoptResize ();
	unchanged ("same size");

	setup (2113, 1320, 0, 0);
	VID_AdoptResize ();
	unchanged ("minimised");

	setup (2113, 1320, 1920, 1200);
	window = NULL;
	VID_AdoptResize ();
	unchanged ("no window");

	setup (2113, 1320, 1920, 1200);
	vid_modenum = -1;
	VID_AdoptResize ();
	unchanged ("no mode yet");

	setup (2113, 1320, 1920, 1200);
	in_mode_set = 1;
	VID_AdoptResize ();
	unchanged ("mode set in progress");

	/* only one axis moving still counts */
	setup (1920, 1199, 1920, 1200);
	VID_AdoptResize ();
	CHECK (WRHeight == 1200 && vid.recalc_refdef, "one axis: WR %dx%d", WRWidth, WRHeight);

	/* #1270: a windowed drag, vid_saveresize 0 -- the request stays */
	setup (800, 600, 1000, 700);
	VID_AdoptResize ();
	CHECK (WRWidth == 1000 && WRHeight == 700, "drag: WR %dx%d", WRWidth, WRHeight);
	CHECK (cvar_writes == 0, "saveresize 0: %d cvar writes", cvar_writes);
	CHECK (vid_modenum == 1, "saveresize 0: mode moved to %d", vid_modenum);
	CHECK (vid_adopted_w == 800 && vid_adopted_h == 600, "saveresize 0: adopted size became %dx%d",
	       vid_adopted_w, vid_adopted_h);
	/* ... and vid_unlock / a failed vid_restart cannot save it either */
	VID_WriteSizeCvars ();
	CHECK (vid_config_glx.integer == 800 && vid_config_gly.integer == 600,
	       "saveresize 0: VID_WriteSizeCvars wrote the dragged %dx%d", vid_config_glx.integer, vid_config_gly.integer);

	/* vid_saveresize 1, windowed: saved, as the engine, mode follows first */
	setup (800, 600, 1000, 700);
	saveresize_on ();
	VID_AdoptResize ();
	CHECK (vid_config_glx.integer == 1000 && vid_config_gly.integer == 700,
	       "saveresize 1: cvars %dx%d", vid_config_glx.integer, vid_config_gly.integer);
	CHECK (cvar_external_writes == 0, "saveresize 1: %d writes armed the vid_restart reminder", cvar_external_writes);
	CHECK (!vid_internal_change, "saveresize 1: vid_internal_change left set");
	CHECK (vid_modenum == 3 && vid_mode.integer == 3, "saveresize 1: mode %d, vid_mode %d", vid_modenum, vid_mode.integer);
	CHECK (conwidth_mode == 3, "saveresize 1: console fitted to mode %d, not the saved one", conwidth_mode);
	CHECK (vid_adopted_w == 1000 && vid_adopted_h == 700, "saveresize 1: adopted %dx%d", vid_adopted_w, vid_adopted_h);
	VID_WriteSizeCvars ();
	CHECK (vid_config_glx.integer == 1000, "saveresize 1: VID_WriteSizeCvars reverted to %d", vid_config_glx.integer);

	/* the engine already inside a change keeps its flag */
	setup (800, 600, 1000, 700);
	saveresize_on ();
	vid_internal_change = true;
	VID_AdoptResize ();
	CHECK (vid_internal_change, "saveresize 1: caller's vid_internal_change cleared");

	/* a size the mode list cannot hold: cvars still saved, mode stays */
	setup (800, 600, 1000, 700);
	saveresize_on ();
	fake_modeforsize = -1;
	VID_AdoptResize ();
	CHECK (vid_config_glx.integer == 1000 && vid_modenum == 1 && vid_mode.integer == 1,
	       "no mode slot: cvar %d, mode %d, vid_mode %d", vid_config_glx.integer, vid_modenum, vid_mode.integer);

	/* fullscreen: the drawable is the desktop, never saved (#645) */
	setup (800, 600, 1920, 1080);
	saveresize_on ();
	fake_flags = SDL_WINDOW_FULLSCREEN;
	VID_AdoptResize ();
	CHECK (cvar_writes == 0 && vid_modenum == 1, "fullscreen: %d writes, mode %d", cvar_writes, vid_modenum);

	/* the console's basis */
	setup (800, 600, 2000, 1400);
	fake_lw = 1000; fake_lh = 700;
	VID_ConBasis (1, &bw, &bh);
#ifdef __EMSCRIPTEN__
	CHECK (bw == 800 && bh == 600, "browser basis %dx%d, not the mode", bw, bh);
#else
	CHECK (bw == 1000 && bh == 700, "windowed basis %dx%d, not the logical window", bw, bh);
#endif
	fake_flags = SDL_WINDOW_FULLSCREEN;
	VID_ConBasis (1, &bw, &bh);
	CHECK (bw == 800 && bh == 600, "fullscreen basis %dx%d", bw, bh);
	fake_flags = 0;
	fake_lok = 0;
	VID_ConBasis (2, &bw, &bh);
	CHECK (bw == 1024 && bh == 768, "failed SDL_GetWindowSize basis %dx%d", bw, bh);
	fake_lok = 1; fake_lw = 0;
	VID_ConBasis (2, &bw, &bh);
	CHECK (bw == 1024 && bh == 768, "zero-width basis %dx%d", bw, bh);
	fake_lw = 1000;
	window = NULL;
	VID_ConBasis (2, &bw, &bh);
	CHECK (bw == 1024 && bh == 768, "no-window basis %dx%d", bw, bh);

	return fails ? 1 : 0;
}
'''


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return cc
    print("FAIL: no C compiler (set CC)")
    sys.exit(1)


def extract(src, name):
    m = re.search(r"^static void %s \([^)]*\)\n\{\n.*?^\}\n" % re.escape(name), src, re.S | re.M)
    return m.group(0) if m else None


# In source order: each may call the ones before it.
LIFTED = ("VID_ConBasis", "VID_RequestSize", "VID_WriteSizeCvars", "VID_SaveResize", "VID_AdoptResize")


def run_unit(vidsdl, cc, work):
    bodies = []
    for name in LIFTED:
        body = extract(vidsdl, name)
        if body is None:
            return ["%s not found in gl_vidsdl.c" % name]
        bodies.append(body)
    c = Path(work) / "t.c"
    c.write_text(HARNESS.replace("@@BODY@@", "\n".join(bodies)))
    errs = []
    for tag, defs in (("desktop", []), ("browser", ["-D__EMSCRIPTEN__"])):
        exe = Path(work) / ("t-" + tag)
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", *defs,
                            "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            return ["harness does not compile (%s): " % tag + (r.stderr.strip().splitlines() or ["?"])[0]]
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        errs += ["%s: %s" % (tag, l[6:]) for l in r.stdout.splitlines() if l.startswith("FAIL: ")] or \
            ([] if r.returncode == 0 else ["%s: harness exited %d" % (tag, r.returncode)])
    return errs


def run_source(vidsdl, insdl, vidh):
    errs = []
    loop = insdl[insdl.find("while (SDL_PollEvent(&event))"):]
    if not loop.startswith("while"):
        errs.append("in_sdl.c: SDL_PollEvent loop not found")
    for ev in ("SDL_EVENT_WINDOW_RESIZED", "SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED",
               "SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED"):
        m = re.search(r"case %s:\n(?:\s*case [A-Z_]+:\n)*\s*vid\.resized = true;\n\s*break;" % ev, loop)
        if not m:
            errs.append("in_sdl.c: %s does not set vid.resized" % ev)
    m = re.search(r"^void GL_BeginRendering \(int \*x, int \*y, int \*width, int \*height\)\n\{\n(.*?)^\}",
                  vidsdl, re.S | re.M)
    if not m:
        errs.append("GL_BeginRendering not found")
    else:
        b = m.group(1)
        call = re.search(r"if \(vid\.resized\)\n\s*VID_AdoptResize \(\);", b)
        if not call:
            errs.append("GL_BeginRendering does not adopt a resize")
        else:
            for later in ("*width = WRWidth", "*height = WRHeight", "R_GPU()"):
                at = b.find(later)
                if at < 0 or at < call.start():
                    errs.append("GL_BeginRendering adopts the resize after %s" % later)
    if not re.search(r"^\s*int\s+resized;", vidh, re.M):
        errs.append("vid.h: viddef_t has no resized field")
    errs += run_source_1270(vidsdl)
    return errs


def run_source_1270(vidsdl):
    errs = []
    m = re.search(r"^static qboolean VID_SetMode \(int modenum\)\n\{\n(.*?)^\}", vidsdl, re.S | re.M)
    if not m:
        return ["VID_SetMode not found"]
    b = m.group(1)
    create = b.find("window = SDL_CreateWindow(")
    if not re.search(r"#ifndef __EMSCRIPTEN__\n(?:\s*/\*.*?\*/\n)?\s*wflags \|= SDL_WINDOW_RESIZABLE;\n#endif",
                     b[:create], re.S):
        errs.append("VID_SetMode: the window is not created SDL_WINDOW_RESIZABLE outside the browser")
    if not re.search(r"#ifndef __EMSCRIPTEN__\n(?:\s*/\*.*?\*/\n)?\s*SDL_SetWindowMinimumSize \(window, 320, 240\);\n#endif",
                     b, re.S):
        errs.append("VID_SetMode: no 320x240 minimum window size outside the browser")
    if not re.search(r'^static cvar_t\s+vid_saveresize = \{"vid_saveresize", "0", CVAR_ARCHIVE\};', vidsdl, re.M):
        errs.append('vid_saveresize is not "0", CVAR_ARCHIVE')
    if "Cvar_RegisterVariable (&vid_saveresize);" not in vidsdl:
        errs.append("vid_saveresize is never registered")
    for fn, sig in (("VID_AdoptWindowSize", r"static void VID_AdoptWindowSize \(int modenum\)"),
                    ("VID_ApplyWindowMode", r"static void VID_ApplyWindowMode \(void\)"),
                    ("Hexenwail_ResizeCanvas", r"EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas \([^)]*\)")):
        m = re.search(r"^%s\n\{\n(.*?)^\}" % sig, vidsdl, re.S | re.M)
        if not m:
            errs.append("%s not found" % fn)
        elif not (re.search(r"WRWidth = vid_adopted_w = \w+;", m.group(1)) and
                  re.search(r"WRHeight = vid_adopted_h = \w+;", m.group(1))):
            errs.append("%s does not record the size it adopts for VID_WriteSizeCvars" % fn)
    m = re.search(r"^static void VID_ConWidth \(int modenum\)\n\{\n(.*?)^\}", vidsdl, re.S | re.M)
    if not m or "VID_ConBasis (modenum, &basew, &baseh);" not in m.group(1):
        errs.append("VID_ConWidth does not fit the console to VID_ConBasis")
    elif "modelist[modenum].height" in m.group(1) or "w > modewidth" in m.group(1):
        errs.append("VID_ConWidth still fits the console to the mode, not the basis")
    return errs


def check(texts, cc):
    with tempfile.TemporaryDirectory() as work:
        return run_unit(texts[VIDSDL], cc, work) + run_source(texts[VIDSDL], texts[INSDL], texts[VIDH])


MUTANTS = [
    (VIDSDL, "dw, dh);\n\tWRWidth = dw;\n\tWRHeight = dh;\n", "dw, dh);\n", "WR not updated"),
    (VIDSDL, "\tVID_ConWidth (vid_modenum);\n\tvid.recalc_refdef = 1;\n}", "\tVID_ConWidth (vid_modenum);\n}",
     "refdef not recomputed"),
    (VIDSDL, "\tvid.resized = false;\n\tif (!window", "\tif (!window", "flag never consumed"),
    (VIDSDL, "\tif (dw == WRWidth && dh == WRHeight)\n\t\treturn;\n", "", "unchanged size recomputes"),
    (VIDSDL, "\tif (dw <= 0 || dh <= 0)\n\t\treturn;\t\t/* minimised */\n", "", "0x0 adopted"),
    (VIDSDL, "!window || vid_modenum < 0 || in_mode_set", "!window || vid_modenum < 0",
     "adopted during a mode set"),
    (VIDSDL, "\tvid.height = vid.conheight = WRHeight;\n\tVID_RecalcInterfaceSize ();\n"
     "\tVID_SaveResize ();\t/* first: it can move the mode the console tracks */\n\tVID_ConWidth (vid_modenum);",
     "\tVID_ConWidth (vid_modenum);\n\tvid.height = vid.conheight = WRHeight;\n\tVID_RecalcInterfaceSize ();\n"
     "\tVID_SaveResize ();",
     "console width from the old size"),
    (VIDSDL, "\tif (dw == WRWidth && dh == WRHeight)", "\tif (dw == WRWidth || dh == WRHeight)",
     "one-axis change ignored"),
    (VIDSDL, "\tif (vid.resized)\n\t\tVID_AdoptResize ();\n\n\t*x = *y = 0;", "\t*x = *y = 0;",
     "GL_BeginRendering never adopts"),
    (VIDSDL, "\tif (vid.resized)\n\t\tVID_AdoptResize ();\n\n\t*x = *y = 0;\n\t*width = WRWidth;\n\t*height = WRHeight;\n",
     "\t*x = *y = 0;\n\t*width = WRWidth;\n\t*height = WRHeight;\n\tif (vid.resized)\n\t\tVID_AdoptResize ();\n",
     "adopted after the frame size was read"),
    (INSDL, "\t\tcase SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:\n", "", "PIXEL_SIZE_CHANGED unhandled"),
    (INSDL, "\t\tcase SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:\n", "", "DISPLAY_SCALE_CHANGED unhandled"),
    (INSDL, "\t\t\tvid.resized = true;\n", "", "event sets nothing"),
    # #1270
    (VIDSDL, "\tif (!vid_saveresize.integer || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))",
     "\tif ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))", "saved under vid_saveresize 0"),
    (VIDSDL, "\tif (!vid_saveresize.integer || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))",
     "\tif (!vid_saveresize.integer)", "fullscreen size saved (#645)"),
    (VIDSDL, "\tvid_internal_change = true;\t/* nothing is pending a vid_restart */\n", "",
     "save arms the vid_restart reminder"),
    (VIDSDL, "\tCvar_SetValueQuick (&vid_config_glx, WRWidth);\n\tCvar_SetValueQuick (&vid_config_gly, WRHeight);\n\tvid_internal_change = saved;",
     "\tvid_internal_change = saved;", "size never saved"),
    (VIDSDL, "\tCvar_SetValueQuick (&vid_config_gly, WRHeight);\n\tvid_internal_change = saved;\n}",
     "\tCvar_SetValueQuick (&vid_config_gly, WRHeight);\n\tvid_internal_change = saved || true;\n}",
     "vid_internal_change left set"),
    (VIDSDL, "\t\tvid_modenum = m;\n\t\tCvar_SetValueQuick (&vid_mode, m);\n", "\t\tCvar_SetValueQuick (&vid_mode, m);\n",
     "mode does not follow the saved size"),
    (VIDSDL, "\tif (m >= 0)\n\t{\n\t\tvid_modenum = m;", "\t{\n\t\tvid_modenum = m;", "mode set to -1"),
    (VIDSDL, "\tvid_adopted_w = WRWidth;\n\tvid_adopted_h = WRHeight;\n\tsaved", "\tsaved",
     "saved size reverted by the next VID_WriteSizeCvars"),
    (VIDSDL, "\tVID_SaveResize ();\t/* first: it can move the mode the console tracks */\n\tVID_ConWidth (vid_modenum);\n",
     "\tVID_ConWidth (vid_modenum);\n\tVID_SaveResize ();\n", "console fitted before the mode moves"),
    (VIDSDL, "\tVID_SaveResize ();\t/* first: it can move the mode the console tracks */\n", "", "VID_SaveResize never called"),
    (VIDSDL, "\t\t\t vid_adopted_w, vid_adopted_h,", "\t\t\t WRWidth, WRHeight,",
     "vid_unlock saves the dragged size"),
    (VIDSDL, "\t\twflags |= SDL_WINDOW_RESIZABLE;\n", "", "window not resizable"),
    (VIDSDL, "\tSDL_SetWindowMinimumSize (window, 320, 240);\n", "", "no minimum size"),
    (VIDSDL, '{"vid_saveresize", "0", CVAR_ARCHIVE}', '{"vid_saveresize", "0", CVAR_NONE}', "vid_saveresize not archived"),
    (VIDSDL, '{"vid_saveresize", "0", CVAR_ARCHIVE}', '{"vid_saveresize", "1", CVAR_ARCHIVE}', "vid_saveresize default 1"),
    (VIDSDL, "\tCvar_RegisterVariable (&vid_saveresize);\n", "", "vid_saveresize unregistered"),
    (VIDSDL, "\tWRWidth = vid_adopted_w = drawable_w;", "\tWRWidth = drawable_w;", "mode set does not record its size"),
    (VIDSDL, "\t\tWRWidth = vid_adopted_w = dw;\n\t\tWRHeight = vid_adopted_h = dh;\n\t\tvid.width",
     "\t\tWRWidth = dw;\n\t\tWRHeight = dh;\n\t\tvid.width", "fullscreen toggle does not record its size"),
    (VIDSDL, "\tWRWidth = vid_adopted_w = dw;\n\tWRHeight = vid_adopted_h = dh;\n\tvid.width",
     "\tWRWidth = dw;\n\tWRHeight = dh;\n\tvid.width", "browser canvas does not record its size"),
    (VIDSDL, "\tif (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))\n\t{\n\t\tint\tlw",
     "\tif (window)\n\t{\n\t\tint\tlw", "console fitted to a fullscreen window"),
    (VIDSDL, "SDL_GetWindowSize (window, &lw, &lh) && lw > 0 && lh > 0", "SDL_GetWindowSize (window, &lw, &lh)",
     "console fitted to a zero-size window"),
    (VIDSDL, "\t\t\t*basew = lw;\n", "", "console basis keeps the mode width"),
    (VIDSDL, "\tVID_ConBasis (modenum, &basew, &baseh);\n\n", "\tbasew = modewidth; baseh = modelist[modenum].height;\n\n",
     "console never fitted to the window"),
]


def main():
    cc = compiler()
    texts = {p: read(p) for p in (VIDSDL, INSDL, VIDH)}
    errs = check(texts, cc)
    if errs:
        for e in errs:
            print("FAIL: " + e)
        sys.exit(1)
    if "--no-mutants" in sys.argv[1:]:
        print("PASS window resize adoption (#1258) and resizable window (#1270), mutants skipped")
        return
    caught = 0
    for path, old, new, what in MUTANTS:
        if texts[path].count(old) != 1:
            print("FAIL: mutant '%s' does not apply (%d matches)" % (what, texts[path].count(old)))
            sys.exit(1)
        m = dict(texts)
        m[path] = texts[path].replace(old, new, 1)
        if not check(m, cc):
            print("FAIL: mutant survived: " + what)
            sys.exit(1)
        caught += 1
    print("PASS window resize adoption (#1258) and resizable window (#1270): %d mutants caught" % caught)


if __name__ == "__main__":
    main()
