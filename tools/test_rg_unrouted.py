#!/usr/bin/env python3
"""Gate test for SDL_GPU startup/gameplay/imagedump unrouted GL call cleanup (#77):
- verifies GL frame-ring lifecycle (GL_Create/Delete/Acquire/ReleaseFrameResources)
  returns early under R_GPU () in engine/h2shared/gl_buffer.c
- verifies GL_Init_NullGL and GL_RendererStatus_f in engine/h2shared/gl_vidsdl.c
  avoid null-table glGetString_fp calls under R_GPU ()
- verifies R_TimeRefresh_f (gl_rmisc.c) and RSurf_Finish (gl_rsurf.c) route to
  RG_Finish () under R_GPU (), and lightmap error drains go through LM_GetError ()
- verifies RG_TexInfo2D (rg_device.h / rg_resource.c) and GL_ImageDumpEntry /
  GL_ImageDump_f (gl_draw.c) route imagedump through SDL_GPU with zero GL calls
- compiles and runs the real GL_ImageDumpEntry under -DUSE_SDL_GPU against fake
  SDL_GPU hooks (valid RGBA8, shrunk picmip, stale/unknown, oversized, non-RGBA8,
  and readback failure)
- verifies wiring mutations fail the gate
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GL_BUFFER = ROOT / "engine/h2shared/gl_buffer.c"
GL_VIDSDL = ROOT / "engine/h2shared/gl_vidsdl.c"
RG_DEVICE = ROOT / "engine/h2shared/rg_device.h"
RG_RESOURCE = ROOT / "engine/h2shared/rg_resource.c"
GL_DRAW = ROOT / "engine/h2shared/gl_draw.c"
GL_RMISC = ROOT / "engine/hexen2/gl_rmisc.c"
GL_RSURF = ROOT / "engine/hexen2/gl_rsurf.c"


def extract_fn(text: str, sig: str, contains: str | None = None) -> str:
    for m in re.finditer(rf"^{re.escape(sig)}\s*\n?\{{", text, re.M):
        pos = m.end()
        depth = 1
        while depth and pos < len(text):
            ch = text[pos]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            pos += 1
        body = text[m.start():pos]
        if contains is None or contains in body:
            return body
    raise AssertionError(f"missing function {sig}")


def check_wiring(
    buf: str,
    vid: str,
    rg_dev: str,
    rg_res: str,
    draw: str,
    rmisc: str,
    rsurf: str,
) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    # 1. GL frame-ring lifecycle guards in gl_buffer.c
    for sig in (
        "void GL_CreateFrameResources (void)",
        "void GL_DeleteFrameResources (void)",
        "void GL_AcquireFrameResources (void)",
        "void GL_ReleaseFrameResources (void)",
    ):
        fn = extract_fn(buf, sig)
        req(
            re.search(r"#ifdef\s+USE_SDL_GPU\b.*?if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*return\s*;", fn, re.S)
            is not None,
            f"gl_buffer.c: {sig} must return early under #ifdef USE_SDL_GPU / if (R_GPU ())",
        )

    # 2. gl_vidsdl.c avoids glGetString_fp under -gpu
    nullgl = extract_fn(vid, "static void GL_Init_NullGL (void)")
    req(
        "glGetString_fp" not in nullgl,
        "gl_vidsdl.c: GL_Init_NullGL must not call glGetString_fp into the null table",
    )
    req(
        'gl_vendor = "Hexenwail";' in nullgl
        and 'gl_renderer = "null GL (SDL_GPU mode)";' in nullgl
        and 'gl_version = "4.3 null GL (SDL_GPU mode)";' in nullgl,
        "gl_vidsdl.c: GL_Init_NullGL must set gl_vendor/gl_renderer/gl_version directly",
    )
    status_fn = extract_fn(vid, "static void GL_RendererStatus_f (void)")
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*glsl_ver\s*=\s*\"4\.30 null GL\"\s*;\s*else\s*#endif\s*glsl_ver\s*=\s*\(const char \*\)glGetString_fp",
            status_fn,
            re.S,
        )
        is not None,
        "gl_vidsdl.c: GL_RendererStatus_f must avoid glGetString_fp under R_GPU ()",
    )

    # 3. RG_TexInfo2D declaration and implementation
    req(
        "qboolean RG_TexInfo2D (GLuint tex, GLint *width, GLint *height, qboolean *rgba8);" in rg_dev,
        "rg_device.h must declare RG_TexInfo2D",
    )
    info_fn = extract_fn(
        rg_res,
        "qboolean RG_TexInfo2D (GLuint tex, GLint *width, GLint *height, qboolean *rgba8)",
    )
    req(
        "if (!t || !t->defined || t->type != RG_TT_2D)" in info_fn,
        "RG_TexInfo2D must reject undefined or non-2D textures",
    )
    req(
        "t->fmt == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM && t->bpp == 4" in info_fn,
        "RG_TexInfo2D must check R8G8B8A8_UNORM and bpp == 4 for RGBA8 readback",
    )

    # 4. imagedump routing in gl_draw.c
    entry_fn = extract_fn(
        draw,
        "static qboolean GL_ImageDumpEntry (const gltexture_t *glt, const char *dirpath,\n"
        "\t\t\t\t   int *written, int *failed, int *stale)",
    )
    req(
        "RG_TexInfo2D (glt->texnum, &w, &h, &rgba8)" in entry_fn,
        "GL_ImageDumpEntry must query RG_TexInfo2D under R_GPU ()",
    )
    req(
        "if (!rgba8)" in entry_fn,
        "GL_ImageDumpEntry must skip non-RGBA8 textures cleanly under R_GPU ()",
    )
    req(
        "RG_ReadTexture (GL_TEXTURE_2D, glt->texnum, 0, GL_RGBA, GL_UNSIGNED_BYTE, buffer)" in entry_fn,
        "GL_ImageDumpEntry must read back RGBA8 pixels via RG_ReadTexture under R_GPU ()",
    )
    dump_fn = extract_fn(draw, "static void GL_ImageDump_f (void)", contains="GL_ImageDumpEntry")
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*!\s*R_GPU\s*\(\s*\)\s*\)\s*#endif\s*\{\s*glGetIntegerv_fp",
            dump_fn,
            re.S,
        )
        is not None,
        "GL_ImageDump_f must guard glGetIntegerv_fp / glPixelStorei_fp setup under !R_GPU ()",
    )
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*!\s*R_GPU\s*\(\s*\)\s*\)\s*#endif\s*\{\s*glPixelStorei_fp",
            dump_fn,
            re.S,
        )
        is not None,
        "GL_ImageDump_f must guard glPixelStorei_fp / R_BindTextureForEdit restore under !R_GPU ()",
    )

    # 5. timerefresh RG_Finish routing in gl_rmisc.c
    tr_fn = extract_fn(rmisc, "static void R_TimeRefresh_f (void)")
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*RG_Finish\s*\(\s*\)\s*;\s*else\s*#endif\s*glFinish_fp\s*\(\s*\)\s*;",
            tr_fn,
            re.S,
        )
        is not None,
        "gl_rmisc.c: R_TimeRefresh_f must call RG_Finish () under R_GPU ()",
    )

    # 6. RSurf_Finish and LM_GetError in gl_rsurf.c
    rfin = extract_fn(rsurf, "static void RSurf_Finish (void)")
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*RG_Finish\s*\(\s*\)\s*;\s*else\s*#endif\s*glFinish_fp\s*\(\s*\)\s*;",
            rfin,
            re.S,
        )
        is not None,
        "gl_rsurf.c: RSurf_Finish must call RG_Finish () under R_GPU ()",
    )
    lme = extract_fn(rsurf, "static GLenum LM_GetError (void)")
    req(
        re.search(
            r"#ifdef\s+USE_SDL_GPU\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*return\s+GL_NO_ERROR\s*;\s*#endif\s*return\s+glGetError_fp\s*\(\s*\)\s*;",
            lme,
            re.S,
        )
        is not None,
        "gl_rsurf.c: LM_GetError must return GL_NO_ERROR under R_GPU ()",
    )
    # No bare glFinish_fp or glGetError_fp outside the two helpers in gl_rsurf.c
    rsurf_rest = rsurf.replace(rfin, "").replace(lme, "")
    req(
        "glFinish_fp" not in rsurf_rest,
        "gl_rsurf.c must route glFinish_fp through RSurf_Finish ()",
    )
    req(
        "glGetError_fp" not in rsurf_rest,
        "gl_rsurf.c must route glGetError_fp through LM_GetError ()",
    )

    return errs


GPU_DUMP_HARNESS = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char byte;
typedef int qboolean;
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
#define true 1
#define false 0
#define MAX_OSPATH 256
#define MAX_QPATH 64
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_WIDTH 0x1000
#define GL_TEXTURE_HEIGHT 0x1001
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401

typedef struct {
	GLuint	texnum;
	int	width, height;
	char	identifier[MAX_QPATH];
} gltexture_t;

static void q_strlcpy (char *dst, const char *src, size_t siz)
{
	snprintf (dst, siz, "%s", src);
}
static int q_snprintf (char *str, size_t size, const char *fmt, ...)
{
	va_list ap;
	int n;
	va_start (ap, fmt);
	n = vsnprintf (str, size, fmt, ap);
	va_end (ap);
	return n;
}
static void Con_Printf (const char *fmt, ...) { (void)fmt; }

/* Any GL call under R_GPU() must fail the test immediately. */
static int gl_calls;
static qboolean glIsTexture_fp (GLuint n) { (void)n; gl_calls++; return false; }
static void R_BindTextureForEdit (GLenum t, GLuint n) { (void)t; (void)n; gl_calls++; }
static void glGetTexLevelParameteriv_fp (GLenum t, GLint l, GLenum p, GLint *v)
{ (void)t; (void)l; (void)p; *v = 0; gl_calls++; }
static void glGetTexImage_fp (GLenum t, GLint l, GLenum f, GLenum ty, void *b)
{ (void)t; (void)l; (void)f; (void)ty; (void)b; gl_calls++; }

static qboolean R_GPU (void) { return true; }

typedef struct {
	GLuint name;
	int w, h;
	qboolean defined, is_2d, rgba8, read_ok;
} fake_rg_t;

static fake_rg_t fake_rg[] = {
	{ 10, 64, 32, true, true, true, true },   /* normal RGBA8 */
	{ 11, 32, 16, true, true, true, true },   /* picmip-shrunk RGBA8 */
	{ 12, 64, 64, true, false, true, true },  /* non-2D (cubemap/3D) */
	{ 13, 128, 128, true, true, true, true }, /* stale oversized */
	{ 14, 64, 64, true, true, false, true },  /* compressed / non-RGBA8 */
	{ 15, 16, 16, true, true, true, false },  /* readback failure */
};

static int rg_reads, pngs, png_w, png_h;
static char png_path[MAX_OSPATH];

static qboolean RG_TexInfo2D (GLuint tex, GLint *w, GLint *h, qboolean *rgba8)
{
	size_t i;
	for (i = 0; i < sizeof(fake_rg) / sizeof(fake_rg[0]); i++) {
		if (fake_rg[i].name == tex && fake_rg[i].defined && fake_rg[i].is_2d) {
			if (w) *w = fake_rg[i].w;
			if (h) *h = fake_rg[i].h;
			if (rgba8) *rgba8 = fake_rg[i].rgba8;
			return true;
		}
	}
	return false;
}

static qboolean RG_ReadTexture (GLenum target, GLuint tex, GLint level, GLenum fmt, GLenum type, void *buf)
{
	size_t i;
	assert (target == GL_TEXTURE_2D && level == 0 && fmt == GL_RGBA && type == GL_UNSIGNED_BYTE);
	rg_reads++;
	for (i = 0; i < sizeof(fake_rg) / sizeof(fake_rg[0]); i++) {
		if (fake_rg[i].name == tex) {
			if (!fake_rg[i].read_ok)
				return false;
			memset (buf, 0x7f, (size_t)fake_rg[i].w * fake_rg[i].h * 4);
			return true;
		}
	}
	return false;
}

static int Image_WritePNG (const char *p, byte *d, int w, int h, int bpp, qboolean up)
{
	assert (bpp == 32 && up == true && d[0] == 0x7f);
	snprintf (png_path, sizeof(png_path), "%s", p);
	png_w = w; png_h = h; pngs++;
	return 1;
}
'''

GPU_DUMP_MAIN = r'''
int main (void)
{
	gltexture_t t;
	int written = 0, failed = 0, stale = 0;

	/* 1. Normal RGBA8 2D texture */
	memset (&t, 0, sizeof(t));
	t.texnum = 10; t.width = 64; t.height = 32;
	snprintf (t.identifier, sizeof(t.identifier), "gfx/menu/title");
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 1 && failed == 0 && stale == 0 && rg_reads == 1 && pngs == 1);
	assert (png_w == 64 && png_h == 32 && !strcmp (png_path, "/dump/gfx_menu_title.png"));

	/* 2. Picmip-shrunk RGBA8 texture */
	t.texnum = 11; t.width = 64; t.height = 32;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 0 && stale == 0 && rg_reads == 2 && png_w == 32 && png_h == 16);

	/* 3. Non-2D texture skipped as stale, no readback */
	t.texnum = 12; t.width = 64; t.height = 64;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 0 && stale == 1 && rg_reads == 2);

	/* 4. Unknown name skipped as stale, no readback */
	t.texnum = 99; t.width = 16; t.height = 16;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 0 && stale == 2 && rg_reads == 2);

	/* 5. Oversized stale texture skipped, no readback */
	t.texnum = 13; t.width = 64; t.height = 64;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 0 && stale == 3 && rg_reads == 2);

	/* 6. Compressed / non-RGBA8 texture skipped cleanly, no RG_ReadTexture call */
	t.texnum = 14; t.width = 64; t.height = 64;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 1 && stale == 3 && rg_reads == 2);

	/* 7. Readback failure counted as failed, no PNG written */
	t.texnum = 15; t.width = 16; t.height = 16;
	assert (GL_ImageDumpEntry (&t, "/dump", &written, &failed, &stale));
	assert (written == 2 && failed == 2 && stale == 3 && rg_reads == 3 && pngs == 2);

	assert (gl_calls == 0);
	printf ("PASS: SDL_GPU imagedump behavioral harness (0 GL calls)\n");
	return 0;
}
'''


def run_gpu_dump_harness(draw_text: str) -> None:
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler to run GL_ImageDumpEntry harness")
    entry = extract_fn(
        draw_text,
        "static qboolean GL_ImageDumpEntry (const gltexture_t *glt, const char *dirpath,\n"
        "\t\t\t\t   int *written, int *failed, int *stale)",
    )
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "gpu_dump.c"
        exe = Path(td) / "gpu_dump"
        src.write_text(GPU_DUMP_HARNESS + "\n" + entry + "\n" + GPU_DUMP_MAIN)
        subprocess.run(
            [cc, "-std=gnu99", "-DUSE_SDL_GPU", "-Wall", "-Werror", "-Wno-unused-function",
             str(src), "-o", str(exe)],
            check=True,
        )
        out = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
        print(out.stdout.strip())


def run_mutants(texts: dict[str, str]) -> int:
    mutants: list[tuple[str, str, str, str]] = [
        ("buf", "GL_CreateFrameResources missing R_GPU guard",
         "void GL_CreateFrameResources (void)\n{\n#ifdef USE_SDL_GPU\n\t/* -gpu streams uploads through rg_buffer.c (RG_Upload); the GL 4.3\n\t * host-buffer ring is never read or written there. */\n\tif (R_GPU ())\n\t\treturn;\n#endif",
         "void GL_CreateFrameResources (void)\n{"),
        ("buf", "GL_DeleteFrameResources missing R_GPU guard",
         "void GL_DeleteFrameResources (void)\n{\n\tint i;\n\n#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\treturn;\n#endif",
         "void GL_DeleteFrameResources (void)\n{\n\tint i;"),
        ("buf", "GL_AcquireFrameResources missing R_GPU guard",
         "void GL_AcquireFrameResources (void)\n{\n\tframeres_t *frame = &frameres[frameres_idx];\n\n#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\treturn;\n#endif",
         "void GL_AcquireFrameResources (void)\n{\n\tframeres_t *frame = &frameres[frameres_idx];"),
        ("buf", "GL_ReleaseFrameResources missing R_GPU guard",
         "void GL_ReleaseFrameResources (void)\n{\n\tframeres_t *frame = &frameres[frameres_idx];\n\n#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\treturn;\n#endif",
         "void GL_ReleaseFrameResources (void)\n{\n\tframeres_t *frame = &frameres[frameres_idx];"),
        ("vid", "GL_Init_NullGL calls glGetString_fp",
         '\tgl_vendor = "Hexenwail";',
         '\tgl_vendor = (const char *)glGetString_fp (GL_VENDOR);'),
        ("vid", "GL_RendererStatus_f calls glGetString_fp under R_GPU",
         '\t\tif (R_GPU ())\n\t\t\tglsl_ver = "4.30 null GL";\n\t\telse',
         '\t\tif (0)\n\t\t\tglsl_ver = "4.30 null GL";\n\t\telse'),
        ("rg_dev", "rg_device.h drops RG_TexInfo2D declaration",
         "qboolean RG_TexInfo2D (GLuint tex, GLint *width, GLint *height, qboolean *rgba8);",
         "/* omitted */"),
        ("rg_res", "RG_TexInfo2D allows non-2D texture",
         "if (!t || !t->defined || t->type != RG_TT_2D)",
         "if (!t || !t->defined)"),
        ("rg_res", "RG_TexInfo2D drops bpp == 4 check",
         "*rgba8 = (t->fmt == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM && t->bpp == 4);",
         "*rgba8 = true;"),
        ("draw", "GL_ImageDumpEntry drops RG_TexInfo2D",
         "if (!RG_TexInfo2D (glt->texnum, &w, &h, &rgba8))",
         "if (0)"),
        ("draw", "GL_ImageDumpEntry drops !rgba8 skip",
         "if (!rgba8)\n\t\t{",
         "if (0)\n\t\t{"),
        ("draw", "GL_ImageDumpEntry drops RG_ReadTexture",
         "if (!RG_ReadTexture (GL_TEXTURE_2D, glt->texnum, 0, GL_RGBA, GL_UNSIGNED_BYTE, buffer))",
         "if (0)"),
        ("draw", "GL_ImageDump_f unguards glGetIntegerv_fp",
         "#ifdef USE_SDL_GPU\n\tif (!R_GPU ())\n#endif\n\t{\n\t\tglGetIntegerv_fp",
         "\t{\n\t\tglGetIntegerv_fp"),
        ("draw", "GL_ImageDump_f unguards glPixelStorei_fp restore",
         "#ifdef USE_SDL_GPU\n\tif (!R_GPU ())\n#endif\n\t{\n\t\tglPixelStorei_fp (GL_PACK_ALIGNMENT, prev_pack);",
         "\t{\n\t\tglPixelStorei_fp (GL_PACK_ALIGNMENT, prev_pack);"),
        ("rmisc", "R_TimeRefresh_f drops RG_Finish",
         "#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\tRG_Finish ();\n\telse\n#endif\n\t\tglFinish_fp ();",
         "\tglFinish_fp ();"),
        ("rsurf", "RSurf_Finish drops RG_Finish",
         "static void RSurf_Finish (void)\n{\n#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\tRG_Finish ();\n\telse\n#endif\n\t\tglFinish_fp ();\n}",
         "static void RSurf_Finish (void)\n{\n\tglFinish_fp ();\n}"),
        ("rsurf", "LM_GetError drops R_GPU early return",
         "static GLenum LM_GetError (void)\n{\n#ifdef USE_SDL_GPU\n\tif (R_GPU ())\n\t\treturn GL_NO_ERROR;\n#endif\n\treturn glGetError_fp ();\n}",
         "static GLenum LM_GetError (void)\n{\n\treturn glGetError_fp ();\n}"),
        ("rsurf", "bare glGetError_fp re-introduced in gl_rsurf.c",
         "while (LM_GetError () != GL_NO_ERROR)",
         "while (glGetError_fp () != GL_NO_ERROR)"),
    ]

    for key, desc, old, new in mutants:
        if old not in texts[key]:
            raise AssertionError(f"mutant target missing for {desc}")
        mutated = dict(texts)
        mutated[key] = texts[key].replace(old, new, 1)
        errs = check_wiring(
            mutated["buf"],
            mutated["vid"],
            mutated["rg_dev"],
            mutated["rg_res"],
            mutated["draw"],
            mutated["rmisc"],
            mutated["rsurf"],
        )
        if not errs:
            raise AssertionError(f"mutant escaped gate: {desc}")
    return len(mutants)


def main() -> None:
    texts = {
        "buf": GL_BUFFER.read_text(),
        "vid": GL_VIDSDL.read_text(),
        "rg_dev": RG_DEVICE.read_text(),
        "rg_res": RG_RESOURCE.read_text(),
        "draw": GL_DRAW.read_text(),
        "rmisc": GL_RMISC.read_text(),
        "rsurf": GL_RSURF.read_text(),
    }
    errs = check_wiring(
        texts["buf"],
        texts["vid"],
        texts["rg_dev"],
        texts["rg_res"],
        texts["draw"],
        texts["rmisc"],
        texts["rsurf"],
    )
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        sys.exit(1)

    run_gpu_dump_harness(texts["draw"])
    nmut = run_mutants(texts)
    print(f"PASS: test_rg_unrouted ({nmut}/{nmut} wiring mutants caught)")


if __name__ == "__main__":
    main()
