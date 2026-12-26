#!/usr/bin/env python3
"""A fullscreen the compositor applies late is still recorded (GitHub #1279).

Under Wayland the compositor applies fullscreen after VID_SetMode's
SDL_SyncWindow can have returned.  VID_AdoptWindowSize read the window flags
then, saw a window, took it for SDL declining fullscreen and wrote
vid_config_fscr 0, and nothing read the flags again: a `-fullscreen` start
under sway saved vid_fullscreen "0" and the next start came up windowed.

Ironwail reads fullscreen from the window flags whenever it syncs; under SDL2
they are set synchronously.  Under SDL3 they change with
SDL_EVENT_WINDOW_ENTER_FULLSCREEN / LEAVE_FULLSCREEN, which in_sdl.c now turns
into vid.resized, and VID_AdoptResize re-reads the flag through
VID_AdoptFullscreen at the next frame (GL, GLES and -gpu all start there).

This lifts fullscreen adoption, the menu and Alt+Enter out of gl_vidsdl.c,
compiles them against a fake SDL and a model of the vid_fullscreen <->
vid_config_fscr mirror, and checks:

  * a window that became fullscreen after the mode set: vid_fullscreen 1, and
    the mirror picks borderless or exclusive from vid_desktopfullscreen;
  * a window that left fullscreen: vid_fullscreen 0;
  * when the cvars already agree with the window, nothing is written;
  * modestate follows the window in every case;
  * the write is engine-made (vid_internal_change set, then restored), so no
    "applied after a vid_restart" reminder;
  * cycling through exclusive leaves Apply available until the selection
    matches the running mode, as does a rejected instant toggle;
  * the menu selects its target even when a console request is not yet
    live, while Alt+Enter always flips the actual window.

and, from the source:

  * in_sdl.c sets vid.resized for ENTER_FULLSCREEN and LEAVE_FULLSCREEN;
  * VID_AdoptResize calls VID_AdoptFullscreen after its no-window / no-mode /
    mode-set guard and before the minimised and same-size returns (entering
    fullscreen at the size the window already has changes no size).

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

HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
typedef int qboolean;
#define true 1
#define false 0
#define SDL_WINDOW_FULLSCREEN 0x1u
typedef struct SDL_Window SDL_Window;
typedef enum { MS_UNINIT, MS_WINDOWED, MS_FULLDIB } modestate_t;
typedef struct { const char *name; const char *string; int integer; } cvar_t;
static SDL_Window *window;
static unsigned fake_flags;
static modestate_t modestate;
static qboolean vid_internal_change;
static cvar_t vid_fullscreen = {"vid_fullscreen"}, vid_config_fscr = {"vid_config_fscr"},
	vid_desktopfullscreen = {"vid_desktopfullscreen"};
static int writes, external_writes;
static int vid_menu_fs, vid_menunum, vid_modenum, vid_menu_fsaa;
static cvar_t vid_config_fsaa;
static int WRWidth, WRHeight, vid_adopted_w, vid_adopted_h;
static struct { int width, height, conwidth, conheight, recalc_refdef; } vid;
static struct { int width, height; } modelist[] = {{800, 600}};
static int window_w, window_h, refuse;
static unsigned SDL_GetWindowFlags (SDL_Window *w) { (void)w; return fake_flags; }
static void Con_DPrintf (const char *fmt, ...) { (void)fmt; }
static void Con_Printf (const char *fmt, ...) { (void)fmt; }
static int SDL_SetWindowFullscreenMode (SDL_Window *w, void *mode) { return mode == NULL; }
static int SDL_SetWindowFullscreen (SDL_Window *w, int fs)
{
	if (refuse) return false;
	fake_flags = fs ? SDL_WINDOW_FULLSCREEN : 0;
	return true;
}
static void SDL_SetWindowSize (SDL_Window *w, int width, int height)
{
	window_w = width;
	window_h = height;
}
static void SDL_GetWindowSizeInPixels (SDL_Window *w, int *width, int *height)
{
	*width = fake_flags ? 1920 : window_w;
	*height = fake_flags ? 1080 : window_h;
}
#define SDL_SyncWindow(w) ((void)0)
#define S_ClearBuffer() ((void)0)
#define VID_RecalcInterfaceSize() ((void)0)
#define VID_WriteSizeCvars() ((void)0)
#define glViewport_fp(x,y,w,h) ((void)0)
#define Key_GetDest() 0
#define key_menu 1
#define IN_MenuPointerFollowDest() ((void)0)
static void Cvar_SetValueQuick (cvar_t *v, int value)
{
	v->integer = value;
	if (v == &vid_config_fscr)
	{
		vid_fullscreen.integer = value != 0;
		if (value) vid_desktopfullscreen.integer = value == 1;
	}
}
/* VID_MirrorFullscreen_f's vid_fullscreen arm, as a model */
static void Cvar_SetQuick (cvar_t *v, const char *s)
{
	v->string = s; v->integer = atoi (s);
	writes++;
	if (!vid_internal_change)
		external_writes++;
	if (v == &vid_fullscreen)
		vid_config_fscr.integer = vid_fullscreen.integer ? (vid_desktopfullscreen.integer ? 1 : 2) : 0;
}

@@BODY@@

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void setup (unsigned flags, int fscr, int desktop)
{
	window = (SDL_Window *)&fake_flags;
	fake_flags = flags;
	modestate = MS_UNINIT;
	vid_internal_change = false;
	vid_config_fscr.integer = fscr;
	vid_menu_fs = fscr;
	vid_fullscreen.integer = fscr != 0;
	vid_desktopfullscreen.integer = desktop;
	writes = external_writes = 0;
	window_w = 900;
	window_h = 700;
	refuse = false;
}

int main (void)
{
	/* the #1279 case: -fullscreen, the mode set saw a window and wrote 0 */
	setup (SDL_WINDOW_FULLSCREEN, 0, 1);
	VID_AdoptFullscreen ();
	CHECK (vid_fullscreen.integer == 1, "entered: vid_fullscreen %d", vid_fullscreen.integer);
	CHECK (vid_config_fscr.integer == 1, "entered borderless: fscr %d", vid_config_fscr.integer);
	CHECK (modestate == MS_FULLDIB, "entered: modestate %d", modestate);
	CHECK (external_writes == 0, "entered: %d writes armed the vid_restart reminder", external_writes);
	CHECK (!vid_internal_change, "entered: vid_internal_change left set");

	/* exclusive preference survives the round trip */
	setup (SDL_WINDOW_FULLSCREEN, 0, 0);
	VID_AdoptFullscreen ();
	CHECK (vid_config_fscr.integer == 2, "entered exclusive: fscr %d", vid_config_fscr.integer);

	/* the engine already inside a change keeps its flag */
	setup (SDL_WINDOW_FULLSCREEN, 0, 1);
	vid_internal_change = true;
	VID_AdoptFullscreen ();
	CHECK (vid_internal_change, "caller's vid_internal_change cleared");

	/* the compositor took fullscreen away */
	setup (0, 1, 1);
	VID_AdoptFullscreen ();
	CHECK (vid_fullscreen.integer == 0 && vid_config_fscr.integer == 0,
	       "left: vid_fullscreen %d, fscr %d", vid_fullscreen.integer, vid_config_fscr.integer);
	CHECK (modestate == MS_WINDOWED, "left: modestate %d", modestate);
	CHECK (vid_desktopfullscreen.integer == 1, "left: preference lost");

	/* already in agreement: nothing written, modestate still follows */
	setup (SDL_WINDOW_FULLSCREEN, 2, 0);
	VID_AdoptFullscreen ();
	CHECK (writes == 0 && vid_config_fscr.integer == 2, "fullscreen agreed: %d writes, fscr %d",
	       writes, vid_config_fscr.integer);
	CHECK (modestate == MS_FULLDIB, "fullscreen agreed: modestate %d", modestate);
	setup (0, 0, 1);
	VID_AdoptFullscreen ();
	CHECK (writes == 0, "windowed agreed: %d writes", writes);
	CHECK (modestate == MS_WINDOWED, "windowed agreed: modestate %d", modestate);

	/* Windowed -> exclusive -> borderless used to strand the borderless
	 * choice with neither a live switch nor an Apply row. */
	CHECK (!VID_MenuStepWindowMode (-1) && VID_MenuWindowModePending () &&
	       VID_MenuNeedApply (), "exclusive not staged");
	CHECK (!VID_MenuStepWindowMode (-1) && vid_menu_fs == 1 &&
	       VID_MenuWindowModePending () && VID_MenuNeedApply (), "borderless lost Apply");
	CHECK (!VID_MenuStepWindowMode (-1) && !VID_MenuWindowModePending () &&
	       !VID_MenuNeedApply (), "cycling back to windowed left Apply");

	/* The driver can refuse a direct toggle: until fullscreen actually
	 * changes the selected mode still has to be actionable. */
	refuse = true;
	VID_MenuAdjustWindowMode (1);
	VID_AdoptFullscreen ();
	CHECK (VID_MenuWindowModePending () && VID_MenuNeedApply (), "refused toggle lost Apply");
	refuse = false;
	fake_flags = SDL_WINDOW_FULLSCREEN;
	VID_AdoptFullscreen ();
	CHECK (!VID_MenuWindowModePending () && !VID_MenuNeedApply (), "live toggle needs Apply");
	vid_menunum = vid_modenum + 1;
	CHECK (!VID_MenuWindowModePending () && VID_MenuNeedApply (), "pending resolution lost Apply");
	vid_menunum = vid_modenum;

	setup (SDL_WINDOW_FULLSCREEN, 2, 0);
	CHECK (!VID_MenuStepWindowMode (1) && !VID_MenuStepWindowMode (1) &&
	       VID_MenuNeedApply (), "staged windowed -> borderless left exclusive live");
	CHECK (!VID_MenuStepWindowMode (1) && !VID_MenuNeedApply (), "return to exclusive needs Apply");

	/* The console staged borderless without restarting the dragged window. */
	setup (0, 1, 1);
	VID_MenuAdjustWindowMode (-1);
	CHECK (!fake_flags && vid_menu_fs == 0 && !vid_config_fscr.integer &&
	       !vid_fullscreen.integer && !VID_MenuNeedApply (), "Windowed entered fullscreen");
	CHECK (window_w == 900 && window_h == 700, "Windowed resized the existing window");
	CHECK (!external_writes && !vid_internal_change, "Windowed armed the restart reminder");
	VID_MenuAdjustWindowMode (1);
	CHECK (fake_flags && vid_menu_fs == 1 && !VID_MenuNeedApply (), "Borderless did not enter");
	VID_MenuAdjustWindowMode (-1);
	CHECK (!fake_flags && !VID_MenuNeedApply () && window_w == 800 && window_h == 600,
	       "leaving borderless did not restore windowed size");

	setup (SDL_WINDOW_FULLSCREEN, 0, 1);
	VID_MenuAdjustWindowMode (1);
	CHECK (fake_flags && vid_menu_fs == 1 && !VID_MenuNeedApply (), "Borderless left fullscreen");

	setup (SDL_WINDOW_FULLSCREEN, 0, 0);
	VID_MenuAdjustWindowMode (1);
	CHECK (fake_flags && vid_menu_fs == 1 && vid_config_fscr.integer == 2 &&
	       VID_MenuNeedApply (), "Borderless bypassed Apply from exclusive");

	setup (0, 2, 0);
	VID_ToggleFullscreen ();
	CHECK (fake_flags && vid_menu_fs == 1 && !VID_MenuNeedApply (), "Alt+Enter used staged exclusive");
	setup (SDL_WINDOW_FULLSCREEN, 2, 0);
	VID_ToggleFullscreen ();
	CHECK (!fake_flags && !vid_menu_fs && !VID_MenuNeedApply (), "Alt+Enter did not leave exclusive");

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
    m = re.search(r"^(?:static )?(?:void|qboolean) %s \([^)]*\)\n\{\n.*?^\}\n" % re.escape(name), src, re.S | re.M)
    return m.group(0) if m else None


def run_unit(vidsdl, cc, work):
    bodies = []
    for name in ("VID_AdoptFullscreen", "VID_MenuWindowModePending", "VID_MenuNeedApply",
                 "VID_ApplyWindowMode", "VID_ToggleFullscreen", "VID_MenuStepWindowMode",
                 "VID_MenuAdjustWindowMode"):
        body = extract(vidsdl, name)
        if body is None:
            return [name + " not found in gl_vidsdl.c"]
        bodies.append(body)
    c = Path(work) / "t.c"
    exe = Path(work) / "t"
    c.write_text(HARNESS.replace("@@BODY@@", "\n".join(bodies)))
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        return ["harness does not compile: " + (r.stderr.strip().splitlines() or ["?"])[0]]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return [l[6:] for l in r.stdout.splitlines() if l.startswith("FAIL: ")] or \
        ([] if r.returncode == 0 else ["harness exited %d" % r.returncode])


def run_source(vidsdl, insdl):
    errs = []
    loop = insdl[insdl.find("while (SDL_PollEvent(&event))"):]
    for ev in ("SDL_EVENT_WINDOW_ENTER_FULLSCREEN", "SDL_EVENT_WINDOW_LEAVE_FULLSCREEN"):
        if not re.search(r"case %s:\n(?:\s*case [A-Z_]+:\n)*\s*vid\.resized = true;\n\s*break;" % ev, loop):
            errs.append("in_sdl.c: %s does not set vid.resized" % ev)
    m = re.search(r"^static void VID_AdoptResize \(void\)\n\{\n(.*?)^\}", vidsdl, re.S | re.M)
    if not m:
        return errs + ["VID_AdoptResize not found"]
    b = m.group(1)
    call = b.find("\tVID_AdoptFullscreen ();\n")
    guard = b.find("in_mode_set)\n\t\treturn;")
    if call < 0:
        errs.append("VID_AdoptResize never re-reads fullscreen")
    else:
        if guard < 0 or call < guard:
            errs.append("VID_AdoptResize re-reads fullscreen before its no-window / mode-set guard")
        for later in ("/* minimised */", "if (dw == WRWidth && dh == WRHeight)"):
            at = b.find(later)
            if at < 0 or at < call:
                errs.append("VID_AdoptResize re-reads fullscreen only after %s" % later)
    return errs


def check(texts, cc):
    with tempfile.TemporaryDirectory() as work:
        return run_unit(texts[VIDSDL], cc, work) + run_source(texts[VIDSDL], texts[INSDL])


MUTANTS = [
    (VIDSDL, "\tmodestate = fs ? MS_FULLDIB : MS_WINDOWED;\n", "", "modestate not followed"),
    (VIDSDL, "\tif ((vid_config_fscr.integer != 0) == fs)\n\t\treturn;\n", "", "agreeing cvars rewritten"),
    (VIDSDL, "\tif ((vid_config_fscr.integer != 0) == fs)", "\tif ((vid_config_fscr.integer != 0) != fs)",
     "the check inverted"),
    (VIDSDL, '\tCvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");', '\tCvar_SetQuick (&vid_fullscreen, "1");',
     "never leaves fullscreen"),
    (VIDSDL, '\tCvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");', '\tCvar_SetQuick (&vid_fullscreen, "0");',
     "the #1279 bug: never enters fullscreen"),
    (VIDSDL, '\tCvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");', '\tCvar_SetQuick (&vid_config_fscr, fs ? "1" : "0");',
     "exclusive preference ignored"),
    (VIDSDL, "\tvid_internal_change = true;\t/* what is running, not a pending request */\n", "",
     "arms the vid_restart reminder"),
    (VIDSDL, '\tCvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");\n\tvid_internal_change = saved;',
     '\tCvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");\n\tvid_internal_change = saved || true;',
     "vid_internal_change left set"),
    (VIDSDL, "\tVID_AdoptFullscreen ();\n\tSDL_GetWindowSizeInPixels (window, &dw, &dh);",
     "\tSDL_GetWindowSizeInPixels (window, &dw, &dh);", "never called"),
    (VIDSDL, "\tVID_AdoptFullscreen ();\n\tSDL_GetWindowSizeInPixels (window, &dw, &dh);\n"
     "\tif (dw <= 0 || dh <= 0)\n\t\treturn;\t\t/* minimised */\n\tif (dw == WRWidth && dh == WRHeight)\n\t\treturn;\n",
     "\tSDL_GetWindowSizeInPixels (window, &dw, &dh);\n"
     "\tif (dw <= 0 || dh <= 0)\n\t\treturn;\t\t/* minimised */\n\tif (dw == WRWidth && dh == WRHeight)\n\t\treturn;\n"
     "\tVID_AdoptFullscreen ();\n",
     "called only when the size changed"),
    (VIDSDL, "\tvid.resized = false;\n\tif (!window || vid_modenum < 0 || in_mode_set)\n\t\treturn;\n\tVID_AdoptFullscreen ();\n",
     "\tvid.resized = false;\n\tVID_AdoptFullscreen ();\n\tif (!window || vid_modenum < 0 || in_mode_set)\n\t\treturn;\n",
     "called with no window or mid mode set"),
    (INSDL, "\t\tcase SDL_EVENT_WINDOW_ENTER_FULLSCREEN:\n", "", "ENTER_FULLSCREEN unhandled"),
    (INSDL, "\t\tcase SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:\n", "", "LEAVE_FULLSCREEN unhandled"),
]


def main():
    cc = compiler()
    texts = {p: read(p) for p in (VIDSDL, INSDL)}
    errs = check(texts, cc)
    if errs:
        for e in errs:
            print("FAIL: " + e)
        sys.exit(1)
    if "--no-mutants" in sys.argv[1:]:
        print("PASS fullscreen re-read (#1279), mutants skipped")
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
    print("PASS fullscreen re-read (#1279): %d mutants caught" % caught)


if __name__ == "__main__":
    main()
