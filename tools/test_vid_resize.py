#!/usr/bin/env python3
"""The window's pixel size is re-read when it changes (GitHub #1258).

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

and, from the source:

  * in_sdl.c's event loop sets vid.resized for RESIZED, PIXEL_SIZE_CHANGED
    and DISPLAY_SCALE_CHANGED;
  * GL_BeginRendering adopts the resize before it reads WRWidth/WRHeight and
    before the -gpu branch returns;
  * viddef_t carries the flag.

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
typedef struct SDL_Window SDL_Window;
static struct { int width, height, conwidth, conheight, recalc_refdef, resized; } vid;
static SDL_Window *window;
static int vid_modenum, in_mode_set, WRWidth, WRHeight;
static int fake_w, fake_h;
static int recalc_calls, conwidth_calls, conwidth_mode, conwidth_saw_w, conwidth_saw_h;
static int SDL_GetWindowSizeInPixels (SDL_Window *w, int *pw, int *ph)
{ (void)w; *pw = fake_w; *ph = fake_h; return 1; }
static void Con_DPrintf (const char *fmt, ...) { (void)fmt; }
static void VID_RecalcInterfaceSize (void) { recalc_calls++; }
static void VID_ConWidth (int m)
{ conwidth_calls++; conwidth_mode = m; conwidth_saw_w = vid.width; conwidth_saw_h = vid.height; }

@@BODY@@

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void setup (int ww, int wh, int fw, int fh)
{
	memset (&vid, 0, sizeof vid);
	window = (SDL_Window *)&vid;
	vid_modenum = 19; in_mode_set = 0;
	WRWidth = ww; WRHeight = wh;
	vid.width = vid.conwidth = 512; vid.height = vid.conheight = 320;
	vid.resized = 1;
	fake_w = fw; fake_h = fh;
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

int main (void)
{
	/* the #1258 case: 1920x1200 at 110%, before and after fullscreen */
	setup (2113, 1320, 1920, 1200);
	VID_AdoptResize ();
	CHECK (WRWidth == 1920 && WRHeight == 1200, "resize: WR %dx%d, expected 1920x1200", WRWidth, WRHeight);
	CHECK (vid.recalc_refdef, "resize: refdef not recomputed");
	CHECK (!vid.resized, "resize: vid.resized left set");
	CHECK (recalc_calls == 1, "resize: VID_RecalcInterfaceSize ran %d times", recalc_calls);
	CHECK (conwidth_calls == 1 && conwidth_mode == 19, "resize: VID_ConWidth %d calls, mode %d",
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
    m = re.search(r"^static void %s \(void\)\n\{\n.*?^\}\n" % re.escape(name), src, re.S | re.M)
    return m.group(0) if m else None


def run_unit(vidsdl, cc, work):
    body = extract(vidsdl, "VID_AdoptResize")
    if body is None:
        return ["VID_AdoptResize not found in gl_vidsdl.c"]
    c = Path(work) / "t.c"
    exe = Path(work) / "t"
    c.write_text(HARNESS.replace("@@BODY@@", body))
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        return ["harness does not compile: " + (r.stderr.strip().splitlines() or ["?"])[0]]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return [l[6:] for l in r.stdout.splitlines() if l.startswith("FAIL: ")] or \
        ([] if r.returncode == 0 else ["harness exited %d" % r.returncode])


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
    (VIDSDL, "\tvid.height = vid.conheight = WRHeight;\n\tVID_RecalcInterfaceSize ();\n\tVID_ConWidth (vid_modenum);",
     "\tVID_ConWidth (vid_modenum);\n\tvid.height = vid.conheight = WRHeight;\n\tVID_RecalcInterfaceSize ();",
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
        print("PASS window resize adoption (#1258), mutants skipped")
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
    print("PASS window resize adoption (#1258): %d mutants caught" % caught)


if __name__ == "__main__":
    main()
