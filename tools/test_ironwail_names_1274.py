#!/usr/bin/env python3
"""The four Ironwail names #1274 ports: r_viewmodel_quake, gl_max_size,
gl_finish and fly.

Each is checked on its own, from the code lifted out of the engine and
compiled against stubs where there is behaviour to run, and from the source
where the point is where a call sits:

r_viewmodel_quake (engine/hexen2/view.c)
  * the gun-height fudge block in V_CalcRefdef, lifted and run: under any
    non-zero value (upstream tests .value) it adds 0.5 / 1 / 2 / 1 at
    viewsize 80 / 90 / 100 / 110 and up, and nothing elsewhere; under 0 it
    adds nothing at any viewsize;
  * the cvar is "1", CVAR_ARCHIVE (Hexen II's gun height, recorded as
    deliberate drift in the scorecard) and V_Init registers it;
  * no other engine file moves the view model by viewsize.

gl_max_size (engine/h2shared/gl_draw.c, gl_vidsdl.c, engine/hexen2/gl_rsurf.c)
  * GL_ApplyMaxSize, lifted and run: 0 or less is the driver's limit, a cap is
    rounded up to a power of two and never exceeds the driver's limit, as
    upstream's TexMgr_SafeTextureSize;
  * the embedded-BSP-mip start level, lifted and run: it skips levels the cap
    cannot hold and stops at mip 3, and Upload8 sends a texture whose mip 3
    still does not fit to GL_Upload32's resample;
  * the cvar is "gl_max_size", "0", CVAR_NONE, registered with a callback;
    GL_Init and GL_Init_NullGL recompute the cap after setting the driver's
    limit; GL_Upload32 and GL_UploadCompressed cap by gl_max_size; the
    lightmap atlas asks gl_hardware_max_size, not the user's cap.

gl_finish (engine/hexen2/gl_rmain.c, gl_rmisc.c, engine/h2shared/rg_frame.c)
  * RG_Finish, lifted and run against a fake fence ring: it waits for every
    fence (keep 0) and books the wait as fence time;
  * the cvar is "0", CVAR_NONE and registered; R_RenderView calls glFinish_fp
    under gl_finish ahead of R_RenderScene, and RG_Finish instead under
    USE_SDL_GPU when R_GPU ().

fly (engine/hexen2/host_cmd.c, engine/hexen2/server/host_cmd.c)
  * Host_Fly_f from both files, lifted and run: toggles MOVETYPE_FLY /
    MOVETYPE_WALK, `fly 1` / `fly 0` set it (any non-zero atof is on), more
    arguments print usage and change nothing, deathmatch, coop and skill 3
    change nothing, and a console-typed fly is forwarded (client) or ignored
    (dedicated) without touching the movetype;
  * both register "fly", and the server's client-command allowlist
    (engine/rust/src/sv_input_h2.rs) lets a client's fly through.

Each check runs on mutants that must fail (`--no-mutants` skips them).  Stock
python3 and a C compiler.  GitHub #1274.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
VIEW = "engine/hexen2/view.c"
DRAW = "engine/h2shared/gl_draw.c"
VIDSDL = "engine/h2shared/gl_vidsdl.c"
RSURF = "engine/hexen2/gl_rsurf.c"
RMAIN = "engine/hexen2/gl_rmain.c"
RMISC = "engine/hexen2/gl_rmisc.c"
RGFRAME = "engine/h2shared/rg_frame.c"
RGDEV = "engine/h2shared/rg_device.h"
HOST = "engine/hexen2/host_cmd.c"
HOSTDED = "engine/hexen2/server/host_cmd.c"
SVINPUT = "engine/rust/src/sv_input_h2.rs"
SCORECARD = "history/ARE_WE_IRONWAIL_YET.md"
FILES = (VIEW, DRAW, VIDSDL, RSURF, RMAIN, RMISC, RGFRAME, RGDEV, HOST, HOSTDED, SVINPUT, SCORECARD)


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return cc
    print("FAIL: no C compiler (set CC)")
    sys.exit(1)


def function(src, sig):
    """A top-level definition whose first line matches `sig`, through its
    closing brace at column 0."""
    m = re.search(r"^%s\n\{\n.*?^\}\n" % sig, src, re.S | re.M)
    return m.group(0) if m else None


def run_c(cc, work, name, code):
    c = Path(work) / (name + ".c")
    exe = Path(work) / name
    c.write_text(code)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c), "-lm"], capture_output=True, text=True)
    if r.returncode:
        return ["%s harness does not compile: %s" % (name, (r.stderr.strip().splitlines() or ["?"])[0])]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    errs = ["%s: %s" % (name, l[6:]) for l in r.stdout.splitlines() if l.startswith("FAIL: ")]
    if not errs and r.returncode:
        errs = ["%s harness exited %d" % (name, r.returncode)]
    return errs


CHECK_MACRO = r'''
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
'''

# ---------------------------------------------------------------- viewmodel

VIEW_HARNESS = r'''
#include <stdio.h>
typedef struct { float value; int integer; } cvar_t;
static cvar_t r_viewmodel_quake, scr_viewsize;
static struct { float origin[3]; } view_s, *view = &view_s;
''' + CHECK_MACRO + r'''
static float fudge (float on, int viewsize)
{
	r_viewmodel_quake.value = on; r_viewmodel_quake.integer = (int)on;
	scr_viewsize.value = (float)viewsize; scr_viewsize.integer = viewsize;
	view->origin[2] = 0;
@@BLOCK@@
	return view->origin[2];
}

int main (void)
{
	static const int sizes[] = { 30, 70, 80, 90, 100, 110, 120, 130, 140 };
	static const float want[] = { 0, 0, 0.5f, 1, 2, 1, 1, 1, 1 };
	unsigned i;
	for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
	{
		CHECK (fudge (1, sizes[i]) == want[i], "r_viewmodel_quake 1, viewsize %d: %g, want %g",
		       sizes[i], fudge (1, sizes[i]), want[i]);
		CHECK (fudge (0.5f, sizes[i]) == want[i], "r_viewmodel_quake 0.5 (upstream reads .value), viewsize %d: %g, want %g",
		       sizes[i], fudge (0.5f, sizes[i]), want[i]);
		CHECK (fudge (0, sizes[i]) == 0, "r_viewmodel_quake 0, viewsize %d: %g, want no fudge",
		       sizes[i], fudge (0, sizes[i]));
	}
	return fails != 0;
}
'''


def check_viewmodel(t, cc, work):
    view = t[VIEW]
    errs = []
    calc = function(view, r"void V_CalcRefdef \(void\)") or function(view, r"static void V_CalcRefdef \(void\)")
    if not calc:
        return ["view.c: V_CalcRefdef not found"]
    m = re.search(r"^\tif \(r_viewmodel_quake\.\w+\)\n\t\{\n.*?^\t\}\n", calc, re.S | re.M)
    if not m:
        errs.append("V_CalcRefdef: the gun-height fudge is not gated on r_viewmodel_quake")
    else:
        errs += run_c(cc, work, "viewmodel", VIEW_HARNESS.replace("@@BLOCK@@", m.group(0)))
    # Every viewsize-keyed move of the view model sits inside that block.
    rest = calc.replace(m.group(0), "") if m else calc
    if re.search(r"scr_viewsize[^\n]*\n\s*view->origin", rest):
        errs.append("V_CalcRefdef moves the view model by viewsize outside the r_viewmodel_quake block")
    if not re.search(r'^cvar_t\s+r_viewmodel_quake = \{"r_viewmodel_quake", "1", CVAR_ARCHIVE\};', view, re.M):
        errs.append('r_viewmodel_quake is not "1", CVAR_ARCHIVE')
    vinit = function(view, r"void V_Init \(void\)") or ""
    if "Cvar_RegisterVariable (&r_viewmodel_quake);" not in vinit:
        errs.append("V_Init does not register r_viewmodel_quake")
    if not re.search(r"^\| `r_viewmodel_quake` \| 1 \| 0 \| deliberate", t[SCORECARD], re.M):
        errs.append("scorecard: r_viewmodel_quake's default 1 is not recorded as deliberate drift")
    return errs


def check_viewmodel_elsewhere():
    """No other engine C file nudges the view model by viewsize."""
    errs = []
    for path in sorted((ROOT / "engine").rglob("*.c")):
        rel = str(path.relative_to(ROOT))
        if rel == VIEW or "/tests/" in rel or rel.startswith("engine/rust/"):
            continue
        src = path.read_text(errors="replace")
        if re.search(r"scr_viewsize\.\w+\s*==\s*100\)\s*\n\s*\w+->origin\[2\]", src):
            errs.append("%s moves a model by viewsize outside r_viewmodel_quake" % rel)
    return errs


VIEW_MUTANTS = [
    (VIEW, '{"r_viewmodel_quake", "1", CVAR_ARCHIVE}', '{"r_viewmodel_quake", "0", CVAR_ARCHIVE}', "default 0"),
    (VIEW, '{"r_viewmodel_quake", "1", CVAR_ARCHIVE}', '{"r_viewmodel_quake", "1", CVAR_NONE}', "not archived"),
    (VIEW, "\tCvar_RegisterVariable (&r_viewmodel_quake);\n", "", "never registered"),
    (VIEW, "\tif (r_viewmodel_quake.value)\n\t{\n", "\tif (1)\n\t{\n", "fudge ignores the cvar"),
    (VIEW, "\tif (r_viewmodel_quake.value)\n\t{\n", "\tif (!r_viewmodel_quake.value)\n\t{\n", "gate inverted"),
    (VIEW, "\tif (r_viewmodel_quake.value)\n\t{\n", "\tif (r_viewmodel_quake.integer)\n\t{\n",
     "fractional value read as 0 (upstream reads .value)"),
    (VIEW, "\t\telse if (scr_viewsize.integer == 100)\n\t\t\tview->origin[2] += 2;\n",
     "\t\telse if (scr_viewsize.integer == 100)\n\t\t\tview->origin[2] += 1;\n", "viewsize 100 step changed"),
    (SCORECARD, "| `r_viewmodel_quake` | 1 | 0 | deliberate", "| `r_viewmodel_quake` | 1 | 0 | open",
     "drift not recorded as deliberate"),
]

# ---------------------------------------------------------------- gl_max_size

MAXSIZE_HARNESS = r'''
#include <stdio.h>
typedef struct cvar_s { const char *name; const char *string; int flags; float value; } cvar_t;
#define CVAR_NONE 0
static int gl_max_size, gl_hardware_max_size;
@@DECL@@
@@APPLY@@
@@CB@@
''' + CHECK_MACRO + r'''
static int cap (int hw, float cvar)
{
	gl_hardware_max_size = hw;
	gl_max_size_cvar.value = cvar;
	GL_ApplyMaxSize ();
	return gl_max_size;
}

/* the embedded-mip start level, as GL_Upload8_EmbeddedMips works it out */
typedef struct { int width, height; } gltexture_t;
static struct { int integer; } gl_picmip;
static int start_level (int w, int h, int picmip, int maxsize)
{
	gltexture_t	g = { w, h }, *glt = &g;
	int		start_mip;
	gl_picmip.integer = picmip;
	gl_max_size = maxsize;
@@START@@
	return start_mip;
}

int main (void)
{
	static const struct { int hw; float cvar; int want; } c[] = {
		{ 16384, 0, 16384 }, { 16384, -5, 16384 }, { 16384, 0.5f, 16384 },
		{ 16384, 256, 256 }, { 16384, 300, 512 }, { 16384, 1, 1 }, { 16384, 3, 4 },
		{ 16384, 16384, 16384 }, { 16384, 20000, 16384 }, { 16384, 1e9f, 16384 },
		{ 16384, 1e30f, 16384 }, { 16384, 1.5f, 1 }, { 16384, -1e30f, 16384 },
		{ 4096, 8192, 4096 }, { 4096, 2048, 2048 },
		{ 10000, 9000, 10000 },		/* rounds to 16384, still capped by the driver's */
		{ 10000, 5000, 8192 },
	};
	unsigned i;
	for (i = 0; i < sizeof c / sizeof c[0]; i++)
	{
		int got = cap (c[i].hw, c[i].cvar);
		CHECK (got == c[i].want, "driver %d, gl_max_size %g: cap %d, want %d", c[i].hw, c[i].cvar, got, c[i].want);
	}
	/* the callback re-derives the cap */
	gl_hardware_max_size = 16384; gl_max_size = 16384;
	gl_max_size_cvar.value = 128;
	GL_MaxSize_f (&gl_max_size_cvar);
	CHECK (gl_max_size == 128, "the cvar callback does not recompute the cap (%d)", gl_max_size);
	gl_max_size_cvar.value = 0;
	GL_MaxSize_f (&gl_max_size_cvar);
	CHECK (gl_max_size == 16384, "gl_max_size 0 does not restore the driver's limit (%d)", gl_max_size);

	CHECK (start_level (256, 256, 0, 16384) == 0, "no cap: start at mip 0 (%d)", start_level (256, 256, 0, 16384));
	CHECK (start_level (256, 256, 0, 64) == 2, "256 under cap 64: mip 2 (%d)", start_level (256, 256, 0, 64));
	CHECK (start_level (256, 128, 0, 64) == 2, "256x128 under cap 64: mip 2 (%d)", start_level (256, 128, 0, 64));
	CHECK (start_level (256, 256, 0, 16) == 3, "256 under cap 16 stops at mip 3 (%d)", start_level (256, 256, 0, 16));
	CHECK (start_level (256, 256, 1, 16384) == 1, "gl_picmip 1 still starts at mip 1 (%d)", start_level (256, 256, 1, 16384));
	CHECK (start_level (64, 64, 2, 256) == 2, "gl_picmip 2 under a loose cap stays 2 (%d)", start_level (64, 64, 2, 256));
	return fails != 0;
}
'''


def check_maxsize(t, cc, work):
    draw, vid, rsurf = t[DRAW], t[VIDSDL], t[RSURF]
    errs = []
    decl = re.search(r'^static cvar_t\s+gl_max_size_cvar = \{"gl_max_size", "0", CVAR_NONE\};', draw, re.M)
    if not decl:
        errs.append('gl_draw.c: no gl_max_size cvar, "0", CVAR_NONE')
    apply_ = function(draw, r"void GL_ApplyMaxSize \(void\)")
    cb = function(draw, r"static void GL_MaxSize_f \(cvar_t \*var\)")
    up = function(draw, r"static void GL_Upload8_EmbeddedMips \(byte \*data, gltexture_t \*glt\)") or ""
    start = re.search(r"(\tstart_mip = gl_picmip\.integer;\n.*?)\n\t/\* walk to starting", up, re.S)
    if not (apply_ and cb and start):
        errs.append("gl_draw.c: GL_ApplyMaxSize, GL_MaxSize_f or the embedded-mip start level not found")
    elif decl:
        errs += run_c(cc, work, "maxsize", MAXSIZE_HARNESS.replace("@@DECL@@", decl.group(0))
                      .replace("@@APPLY@@", apply_).replace("@@CB@@", cb).replace("@@START@@", start.group(1)))
    dinit = function(draw, r"void Draw_Init \(void\)") or ""
    if not re.search(r"Cvar_RegisterVariable \(&gl_max_size_cvar\);\n\s*Cvar_SetCallback \(&gl_max_size_cvar, GL_MaxSize_f\);", dinit):
        errs.append("Draw_Init does not register gl_max_size with its callback")
    for fn, setter in (("GL_Init", r"glGetIntegerv_fp\(GL_MAX_TEXTURE_SIZE, &gl_hardware_max_size\);"),
                       ("GL_Init_NullGL", r"gl_hardware_max_size = RG_MaxTextureSize \(\);")):
        body = function(vid, r"static void %s \(void\)" % fn) or ""
        m = re.search(setter, body)
        if not m:
            errs.append("gl_vidsdl.c %s does not set gl_hardware_max_size" % fn)
        elif "GL_ApplyMaxSize ();" not in body[m.end():]:
            errs.append("gl_vidsdl.c %s does not recompute the cap after the driver's limit" % fn)
    u32 = function(draw, r"static void GL_Upload32 \(unsigned int \*data, gltexture_t \*glt\)") or ""
    if not ("if (scaled_width > gl_max_size)" in u32 and "if (scaled_height > gl_max_size)" in u32):
        errs.append("GL_Upload32 no longer caps by gl_max_size")
    comp = function(draw, r"static void GL_UploadCompressed \([^)]*\)") or ""
    if "r->mipw[first] > gl_max_size || r->miph[first] > gl_max_size" not in comp:
        errs.append("GL_UploadCompressed no longer drops levels by gl_max_size")
    u8 = function(draw, r"static void GL_Upload8 \([^)]*\)") or ""
    if "(glt->width >> 3) <= gl_max_size && (glt->height >> 3) <= gl_max_size" not in u8:
        errs.append("GL_Upload8 sends embedded mips the cap cannot hold past GL_Upload32")
    if not re.search(r"LM_ATLAS_WIDTH > gl_hardware_max_size \|\| lm_atlas_height > gl_hardware_max_size", rsurf):
        errs.append("gl_rsurf.c: the lightmap atlas does not ask the driver's limit")
    return errs


MAXSIZE_MUTANTS = [
    (DRAW, '{"gl_max_size", "0", CVAR_NONE}', '{"gl_max_size", "256", CVAR_NONE}', "default 256"),
    (DRAW, "\t\twhile (pad < cap)\n\t\t\tpad <<= 1;\n", "\t\tpad = cap;\n", "cap not rounded to a power of two"),
    (DRAW, "\t\tif (pad < size)\n\t\t\tsize = pad;\n", "\t\tsize = pad;\n", "rounded cap past the driver's limit"),
    (DRAW, "\tif (v >= 1 && v < size)\n", "\tif (v < size)\n", "negative cap applied"),
    (DRAW, "\t(void) var;\n\tGL_ApplyMaxSize ();\n", "\t(void) var;\n", "callback does nothing"),
    (DRAW, "\t\tCvar_SetCallback (&gl_max_size_cvar, GL_MaxSize_f);\n", "", "no callback"),
    (VIDSDL, "\tgl_hardware_max_size = RG_MaxTextureSize ();\n\tGL_ApplyMaxSize ();\n",
     "\tgl_hardware_max_size = RG_MaxTextureSize ();\n", "-gpu never recomputes the cap"),
    (VIDSDL, "\t\tSys_Error (\"hardware capable of min. 256k opengl texture size needed\");\n\tGL_ApplyMaxSize ();\n",
     "\t\tSys_Error (\"hardware capable of min. 256k opengl texture size needed\");\n", "GL never recomputes the cap"),
    (RSURF, "(LM_ATLAS_WIDTH > gl_hardware_max_size || lm_atlas_height > gl_hardware_max_size)",
     "(LM_ATLAS_WIDTH > gl_max_size || lm_atlas_height > gl_max_size)", "user cap kills the lightmap atlas"),
    (DRAW, "\twhile (start_mip < 3 &&\n", "\twhile (0 &&\n", "embedded mips ignore the cap"),
    (DRAW, "\twhile (start_mip < 3 &&\n", "\twhile (start_mip < 4 &&\n", "embedded mips walk past mip 3"),
    (DRAW, "\t    && (glt->width >> 3) <= gl_max_size && (glt->height >> 3) <= gl_max_size\n", "",
     "oversized embedded mips not resampled"),
]

# ---------------------------------------------------------------- gl_finish

FINISH_HARNESS = r'''
#include <stdio.h>
typedef unsigned long long Uint64;
static Uint64 now, rgf_frame_fence_ns;
static int waited_keep = -1;
static Uint64 SDL_GetTicksNS (void) { return now; }
static void RGF_FencesWait (int keep) { waited_keep = keep; now += 5000; }
@@FINISH@@
''' + CHECK_MACRO + r'''
int main (void)
{
	now = 100; rgf_frame_fence_ns = 7;
	RG_Finish ();
	CHECK (waited_keep == 0, "RG_Finish keeps %d frames in flight, want 0", waited_keep);
	CHECK (rgf_frame_fence_ns == 5007, "RG_Finish's wait is not booked as fence time (%llu)", rgf_frame_fence_ns);
	return fails != 0;
}
'''


def check_finish(t, cc, work):
    rmain, rmisc, rgf, rgd = t[RMAIN], t[RMISC], t[RGFRAME], t[RGDEV]
    errs = []
    if not re.search(r'^cvar_t\s+gl_finish = \{"gl_finish", "0", CVAR_NONE\};', rmain, re.M):
        errs.append('gl_rmain.c: gl_finish is not "0", CVAR_NONE')
    if "Cvar_RegisterVariable (&gl_finish);" not in rmisc:
        errs.append("gl_rmisc.c does not register gl_finish")
    rv = function(rmain, r"void R_RenderView \(void\)") or ""
    m = re.search(r"\tif \(gl_finish\.value\)\n\t\{\n#ifdef USE_SDL_GPU\n\t\tif \(R_GPU\(\)\)\n\t\t\tRG_Finish \(\);\n"
                  r"\t\telse\n#endif\n\t\t\tglFinish_fp \(\);\n\t\}\n", rv)
    if not m:
        errs.append("R_RenderView: no glFinish_fp / RG_Finish under gl_finish")
    else:
        scene = rv.find("R_RenderScene ();")
        if scene < 0 or scene < m.start():
            errs.append("R_RenderView: gl_finish waits after the scene is drawn, not before")
    fin = function(rgf, r"void RG_Finish \(void\)")
    if not fin:
        errs.append("rg_frame.c: no RG_Finish")
    else:
        errs += run_c(cc, work, "finish", FINISH_HARNESS.replace("@@FINISH@@", fin))
    if not re.search(r"^void\s+RG_Finish \(void\);", rgd, re.M):
        errs.append("rg_device.h does not declare RG_Finish")
    if not re.search(r'#ifdef USE_SDL_GPU\n#include "rg_device.h"', rmain):
        errs.append("gl_rmain.c does not include rg_device.h under USE_SDL_GPU")
    return errs


FINISH_MUTANTS = [
    (RMAIN, '{"gl_finish", "0", CVAR_NONE}', '{"gl_finish", "1", CVAR_NONE}', "default 1"),
    (RMISC, "\tCvar_RegisterVariable (&gl_finish);\n", "", "never registered"),
    (RMAIN, "\t\telse\n#endif\n\t\t\tglFinish_fp ();\n", "\t\telse\n#endif\n\t\t\t;\n", "GL never finishes"),
    (RMAIN, "\t\tif (R_GPU())\n\t\t\tRG_Finish ();\n", "\t\tif (R_GPU())\n\t\t\t;\n", "-gpu never waits"),
    (RGFRAME, "\tRGF_FencesWait (0);\n\trgf_frame_fence_ns +=", "\tRGF_FencesWait (1);\n\trgf_frame_fence_ns +=",
     "-gpu leaves a frame in flight"),
    (RGFRAME, "\trgf_frame_fence_ns += SDL_GetTicksNS () - t0;", "\t(void) t0;", "wait counted as CPU"),
]

# ---------------------------------------------------------------- fly

FLY_HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
typedef int qboolean;
#define true 1
#define false 0
#define MOVETYPE_NONE 0
#define MOVETYPE_WALK 3
#define MOVETYPE_FLY 5
#define MOVETYPE_NOCLIP 8
enum { src_client, src_command };
static int cmd_source;
static float dm, coop;
static struct { float *deathmatch, *coop; } sv_globals = { &dm, &coop };
static struct { int integer; } skill;
static struct { struct { float movetype; } v; } player, *sv_player = &player;
static int argc_; static const char *argv_[4];
static int Cmd_Argc (void) { return argc_; }
static const char *Cmd_Argv (int i) { return i < argc_ ? argv_[i] : ""; }
static int forwarded;
static void Cmd_ForwardToServer (void) { forwarded++; }
static char printed[256];
static void SV_ClientPrintf (unsigned int u, const char *fmt, ...)
{ va_list a; (void)u; va_start (a, fmt); vsnprintf (printed, sizeof printed, fmt, a); va_end (a); }
@@FLY@@
''' + CHECK_MACRO + r'''
static float run (int src, float mt, int n, const char *a1, const char *a2)
{
	cmd_source = src; player.v.movetype = mt; printed[0] = 0; forwarded = 0;
	argc_ = n; argv_[0] = "fly"; argv_[1] = a1; argv_[2] = a2;
	Host_Fly_f ();
	return player.v.movetype;
}

int main (void)
{
	dm = coop = 0; skill.integer = 1;
	CHECK (run (src_client, MOVETYPE_WALK, 1, 0, 0) == MOVETYPE_FLY && !strcmp (printed, "flymode ON\n"),
	       "fly from walking does not fly (%g, '%s')", player.v.movetype, printed);
	CHECK (run (src_client, MOVETYPE_FLY, 1, 0, 0) == MOVETYPE_WALK && !strcmp (printed, "flymode OFF\n"),
	       "fly while flying does not walk (%g, '%s')", player.v.movetype, printed);
	CHECK (run (src_client, MOVETYPE_NOCLIP, 1, 0, 0) == MOVETYPE_FLY, "fly from noclip does not fly");
	CHECK (run (src_client, MOVETYPE_FLY, 2, "1", 0) == MOVETYPE_FLY && !strcmp (printed, "flymode ON\n"),
	       "fly 1 while flying does not stay flying");
	CHECK (run (src_client, MOVETYPE_WALK, 2, "0", 0) == MOVETYPE_WALK && !strcmp (printed, "flymode OFF\n"),
	       "fly 0 while walking does not stay walking");
	CHECK (run (src_client, MOVETYPE_NOCLIP, 2, "0", 0) == MOVETYPE_WALK, "fly 0 from noclip does not walk");
	CHECK (run (src_client, MOVETYPE_WALK, 2, "0.5", 0) == MOVETYPE_FLY, "fly 0.5 is not on");
	CHECK (run (src_client, MOVETYPE_WALK, 3, "1", "2") == MOVETYPE_WALK && strstr (printed, "fly [value]"),
	       "fly with two arguments changes the movetype or prints no usage");
	skill.integer = 2;
	CHECK (run (src_client, MOVETYPE_WALK, 1, 0, 0) == MOVETYPE_FLY, "skill 2 refuses fly");
	skill.integer = 3;
	CHECK (run (src_client, MOVETYPE_WALK, 1, 0, 0) == MOVETYPE_WALK && !printed[0], "skill 3 allows fly");
	skill.integer = 1; dm = 1;
	CHECK (run (src_client, MOVETYPE_WALK, 1, 0, 0) == MOVETYPE_WALK && !printed[0], "deathmatch allows fly");
	dm = 0; coop = 1;
	CHECK (run (src_client, MOVETYPE_WALK, 1, 0, 0) == MOVETYPE_WALK && !printed[0], "coop allows fly");
	coop = 0;
	run (src_command, MOVETYPE_WALK, 1, 0, 0);
	CHECK (player.v.movetype == MOVETYPE_WALK && !printed[0], "a typed fly changes the movetype locally");
#ifdef CLIENT
	CHECK (forwarded == 1, "the client does not forward a typed fly to the server");
#else
	CHECK (forwarded == 0, "the dedicated server forwards");
#endif
	return fails != 0;
}
'''


def check_fly(t, cc, work):
    errs = []
    for rel, define in ((HOST, "#define CLIENT\n"), (HOSTDED, "")):
        src = t[rel]
        fly = function(src, r"static void Host_Fly_f \(void\)")
        if not fly:
            errs.append("%s: no Host_Fly_f" % rel)
            continue
        errs += ["%s: %s" % (rel, e) for e in
                 run_c(cc, work, "fly_" + ("client" if define else "ded"), define + FLY_HARNESS.replace("@@FLY@@", fly))]
        init = function(src, r"void Host_InitCommands \(void\)") or ""
        if 'Cmd_AddCommand ("fly", Host_Fly_f);' not in init:
            errs.append("%s: Host_InitCommands does not register fly" % rel)
    if 'b"fly"' not in t[SVINPUT]:
        errs.append("sv_input_h2.rs: the server's client-command allowlist drops fly")
    return errs


FLY_MUTANTS = [
    (HOST, "\tif (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)\n\t\treturn;\n\n\tswitch",
     "\tif (*sv_globals.deathmatch || skill.integer > 2)\n\t\treturn;\n\n\tswitch", "coop allowed (client)"),
    (HOSTDED, "\tif (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)\n\t\treturn;\n\n\tswitch",
     "\tif (*sv_globals.deathmatch || *sv_globals.coop)\n\t\treturn;\n\n\tswitch", "skill 3 allowed (dedicated)"),
    (HOST, "\tsv_player->v.movetype = on ? MOVETYPE_FLY : MOVETYPE_WALK;",
     "\tsv_player->v.movetype = on ? MOVETYPE_FLY : MOVETYPE_NOCLIP;", "off goes to noclip"),
    (HOST, "\t\ton = (atof (Cmd_Argv(1)) != 0);", "\t\ton = (atoi (Cmd_Argv(1)) != 0);", "fly 0.5 read as off"),
    (HOSTDED, "\t\ton = (sv_player->v.movetype != MOVETYPE_FLY);", "\t\ton = true;", "no toggle (dedicated)"),
    (HOST, '\tCmd_AddCommand ("fly", Host_Fly_f);\n', "", "client never registers fly"),
    (HOSTDED, '\tCmd_AddCommand ("fly", Host_Fly_f);\n', "", "dedicated never registers fly"),
    (HOST, "\tif (cmd_source == src_command)\n\t{\n\t\tCmd_ForwardToServer ();\n\t\treturn;\n\t}\n\n\tif (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)\n\t\treturn;\n\n\tswitch",
     "\tif (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)\n\t\treturn;\n\n\tswitch",
     "typed fly not forwarded"),
]

ITEMS = (
    ("r_viewmodel_quake", lambda t, cc, w: check_viewmodel(t, cc, w) + check_viewmodel_elsewhere(), VIEW_MUTANTS),
    ("gl_max_size", check_maxsize, MAXSIZE_MUTANTS),
    ("gl_finish", check_finish, FINISH_MUTANTS),
    ("fly", check_fly, FLY_MUTANTS),
)


def main():
    cc = compiler()
    texts = {p: (ROOT / p).read_text(encoding="utf-8") for p in FILES}
    mutants = "--no-mutants" not in sys.argv[1:]
    bad = False
    with tempfile.TemporaryDirectory() as work:
        for name, check, muts in ITEMS:
            errs = check(texts, cc, work)
            if errs:
                for e in errs:
                    print("FAIL: %s: %s" % (name, e))
                bad = True
                continue
            caught = 0
            if mutants:
                for path, old, new, what in muts:
                    if texts[path].count(old) != 1:
                        print("FAIL: %s: mutant '%s' does not apply (%d matches)" % (name, what, texts[path].count(old)))
                        bad = True
                        continue
                    m = dict(texts)
                    m[path] = texts[path].replace(old, new, 1)
                    if not check(m, cc, work):
                        print("FAIL: %s: mutant survived: %s" % (name, what))
                        bad = True
                        continue
                    caught += 1
            print("PASS %s (#1274)%s" % (name, ": %d mutants caught" % caught if mutants else ", mutants skipped"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
