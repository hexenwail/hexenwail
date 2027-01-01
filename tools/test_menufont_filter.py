#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the big menu font (bigfont2 / menufont) point-samples by default (#3630).

Compiles the real Draw_Init, Draw_ApplyExternalFonts, GL_LoadTexture,
GL_SetTextureFilter, Draw_SetUIFilter and Draw_UIFilter_f from
engine/h2shared/gl_draw.c and checks observable R_TexSetFilter sampler state
for charset, smallcharset, menufont, external gfx/menu/bigfont2 and conback:
  - out-of-the-box startup (registered gl_menu_linear default),
  - an archived gl_menu_linear "-1" carried over from a 0.8.1.12 config.cfg,
  - explicit gl_menu_linear "1" smoothing opt-in, and
  - r_texture_external_hud "1" replacement font packs.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hashindex.c"
#include "gl_draw.c"

viddef_t vid;
client_static_t cls;
int glwidth = 640, glheight = 480;
int gl_hardware_max_size = 4096;
int gl_max_size = 4096;
float gl_max_anisotropy = 1.0f;
qboolean gl_have_bptc = false;
int gl_texlevel = 0;
int host_framecount = 1;
cvar_t gl_log_texgen = {"gl_log_texgen", "0", CVAR_NONE};
cvar_t r_wateralpha = {"r_wateralpha", "1", CVAR_NONE};
cvar_t r_model_alpha = {"r_model_alpha", "1", CVAR_NONE};
cvar_t r_texture_external_hud = {"r_texture_external_hud", "0", CVAR_ARCHIVE};
gl_renderer_caps_t gl_renderer_caps;
glprogram_t gl_shader_2d;
unsigned int d_8to24table[256];
unsigned int gl_quakepalette[256];
const int ColorIndex[16] = {0};
const unsigned int ColorPercent[16] = {0};
long fs_filesize;

static GLuint next_tex = 1;
static GLuint bound_tex;
static GLint min_filter[64];
static GLint mag_filter[64];

static byte hunk_buf[4 * 1024 * 1024];
static int hunk_pos;

int Hunk_LowMark (void) { return hunk_pos; }
void Hunk_FreeToLowMark (int mark) { assert(mark >= 0 && mark <= hunk_pos); hunk_pos = mark; }
void *Hunk_AllocName (int size, const char *name)
{
	void *p;
	(void)name;
	size = (size + 15) & ~15;
	assert(hunk_pos + size <= (int)sizeof(hunk_buf));
	p = &hunk_buf[hunk_pos];
	memset(p, 0, (size_t)size);
	hunk_pos += size;
	return p;
}
void *Hunk_Alloc (int size) { return Hunk_AllocName(size, "test"); }

byte h2_rs_water_byte (float w, float m) { (void)w; (void)m; return 255; }

void R_GenTextures (GLsizei n, GLuint *textures)
{
	for (GLsizei i = 0; i < n; i++)
		textures[i] = next_tex++;
}

void R_DeleteTextures (GLsizei n, const GLuint *textures) { (void)n; (void)textures; }

void R_BindTextureSlot (GLuint slot, GLuint tex)
{
	assert(slot == 0 && tex < 64);
	bound_tex = tex;
}

void R_BindTextureForEdit (GLenum target, GLuint tex) { (void)target; bound_tex = tex; }

void R_TexImage2D (GLenum target, GLuint tex, GLint level, GLint internalformat,
		   GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)
{
	(void)target; (void)tex; (void)level; (void)internalformat;
	(void)width; (void)height; (void)format; (void)type; (void)pixels;
}

void R_TexCompressedImage2D (GLenum target, GLuint tex, GLint level, GLenum internalformat,
			     GLsizei width, GLsizei height, GLsizei imageSize, const void *data)
{
	(void)target; (void)tex; (void)level; (void)internalformat;
	(void)width; (void)height; (void)imageSize; (void)data;
}

void R_TexSetFilter (GLenum target, GLuint tex, GLint minf, GLint magf)
{
	assert(target == GL_TEXTURE_2D && tex == bound_tex && tex < 64);
	min_filter[tex] = minf;
	mag_filter[tex] = magf;
}

void R_TexSetWrap (GLenum target, GLuint tex, GLint wrap)
{
	assert(target == GL_TEXTURE_2D && tex == bound_tex);
	(void)wrap;
}

void R_TexParameterf (GLenum target, GLuint tex, GLenum pname, GLfloat param)
{
	(void)target; (void)tex; (void)pname; (void)param;
}

void R_TexParameteri (GLenum target, GLuint tex, GLenum pname, GLint param)
{
	(void)target; (void)tex; (void)pname; (void)param;
}

void R_SetBlend (qboolean enabled) { (void)enabled; }
void GL_SetAlphaThreshold (float t) { (void)t; }
void GL_ImmBegin (void) {}
void GL_ImmColor4f (float r, float g, float b, float a) { (void)r; (void)g; (void)b; (void)a; }
void GL_ImmQuad2f (float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1)
{
	(void)x0; (void)y0; (void)x1; (void)y1; (void)s0; (void)t0; (void)s1; (void)t1;
}
void GL_ImmEnd (GLenum mode, const glprogram_t *prog) { (void)mode; (void)prog; }

void Cvar_RegisterVariable (cvar_t *variable)
{
	variable->value = (float)atof(variable->string);
	variable->integer = atoi(variable->string);
}

void Cvar_SetCallback (cvar_t *var, cvarcallback_t func) { (void)var; (void)func; }
void Cmd_AddCommand (const char *cmd_name, xcommand_t function) { (void)cmd_name; (void)function; }
int Cmd_Argc (void) { return 0; }
const char *Cmd_Argv (int arg) { (void)arg; return ""; }

void Cvar_SetQuick (cvar_t *var, const char *val)
{
	var->string = (char *)val;
	var->value = (float)atof(val);
	var->integer = atoi(val);
}

void Cvar_SetValueQuick (cvar_t *var, float val)
{
	var->value = val;
	var->integer = (int)val;
}

size_t q_strlcpy (char *dst, const char *src, size_t siz)
{
	size_t len = strlen(src);
	if (siz > 0)
	{
		size_t n = len >= siz ? siz - 1 : len;
		memcpy(dst, src, n);
		dst[n] = '\0';
	}
	return len;
}
int q_strcasecmp (const char *s1, const char *s2) { return strcasecmp(s1, s2); }
int q_strncasecmp (const char *s1, const char *s2, size_t n) { return strncasecmp(s1, s2, n); }
int q_snprintf (char *str, size_t size, const char *format, ...) { (void)format; if (size) str[0] = 0; return 0; }

int Draw_ApplyCharsetVariant (unsigned char *dst, const unsigned char *src, int len, int variant)
{
	(void)variant;
	memcpy(dst, src, (size_t)len);
	return 0;
}
unsigned short CRC_Block (unsigned char *start, int count) { (void)start; (void)count; return 1; }
void VID_AutoConScale (void) {}
void SwapPic (qpic_t *pic) { (void)pic; }
int PP_SceneSamples (void) { return 0; }
int TexMgr_NumTextures (void) { return 0; }
const gltexture_t *TexMgr_TextureAt (int idx, int *texflags) { (void)idx; (void)texflags; return NULL; }
qboolean Image_WritePNG (const char *name, byte *data, int w, int h, int bpp, qboolean flip)
{
	(void)name; (void)data; (void)w; (void)h; (void)bpp; (void)flip;
	return false;
}
char *FS_MakePath_BUF (int base, int *error, char *buf, size_t siz, const char *path)
{
	(void)base; (void)error; (void)path;
	if (siz) buf[0] = 0;
	return buf;
}
int Sys_mkdir (const char *path, qboolean crash) { (void)path; (void)crash; return 0; }
GLboolean (*glIsTexture_fp)(GLuint);
void (*glGetTexLevelParameteriv_fp)(GLenum, GLint, GLenum, GLint *);
void (*glGetTexImage_fp)(GLenum, GLint, GLenum, GLenum, void *);
void (*glGetIntegerv_fp)(GLenum, GLint *);
void (*glPixelStorei_fp)(GLenum, GLint);
void CON_Printf (unsigned int flags, const char *fmt, ...) { (void)flags; (void)fmt; }
void Sys_Error (const char *error, ...) { fprintf(stderr, "Sys_Error: %s\n", error); abort(); }

static byte fake_conchars[CONCHARS_BYTES];
static byte fake_tinyfont[128 * 32];
static struct { int width, height; byte data[160 * 80]; } fake_bigfont = { 160, 80, {1} };
static struct { int width, height; byte data[320 * 200]; } fake_conback = { 320, 200, {2} };
static struct { int width, height; byte data[64 * 64]; } fake_backtile = { 64, 64, {3} };

byte *FS_LoadTempFile (const char *path, unsigned int *path_id)
{
	(void)path_id;
	if (!strcmp(path, "gfx/menu/conchars.lmp"))
	{
		fs_filesize = sizeof(fake_conchars);
		return fake_conchars;
	}
	if (!strcmp(path, "gfx/menu/bigfont2.lmp"))
	{
		fs_filesize = sizeof(fake_bigfont);
		return (byte *)&fake_bigfont;
	}
	if (!strcmp(path, "gfx/menu/conback.lmp"))
	{
		fs_filesize = sizeof(fake_conback);
		return (byte *)&fake_conback;
	}
	if (!strcmp(path, "gfx/menu/backtile.lmp"))
	{
		fs_filesize = sizeof(fake_backtile);
		return (byte *)&fake_backtile;
	}
	return NULL;
}

void *W_GetLumpName (const char *name)
{
	assert(!strcmp(name, "tinyfont"));
	return fake_tinyfont;
}

byte *IMG_LoadExternalTexture (const char *name, int *width, int *height, qboolean *has_alpha)
{
	byte *buf;
	(void)name;
	*width = 160;
	*height = 80;
	*has_alpha = true;
	buf = (byte *)calloc(160 * 80 * 4, 1);
	assert(buf != NULL);
	return buf;
}

static void assert_nearest (GLuint tex)
{
	assert(tex > 0 && tex < 64);
	if (min_filter[tex] != GL_NEAREST || mag_filter[tex] != GL_NEAREST)
	{
		fprintf(stderr, "expected GL_NEAREST on tex %u, got (%d, %d)\n",
			tex, min_filter[tex], mag_filter[tex]);
		exit(2);
	}
}

static void assert_linear (GLuint tex)
{
	assert(tex > 0 && tex < 64);
	if (min_filter[tex] != GL_LINEAR || mag_filter[tex] != GL_LINEAR)
	{
		fprintf(stderr, "expected GL_LINEAR on tex %u, got (%d, %d)\n",
			tex, min_filter[tex], mag_filter[tex]);
		abort();
	}
}

int main (void)
{
	cls.state = ca_connected;
	Draw_Init();

	/* 1. Registered default of gl_menu_linear must be 0, not -1 (#3630). */
	if (gl_menu_linear.integer != 0 || strcmp(gl_menu_linear.string, "0") != 0)
	{
		fprintf(stderr, "gl_menu_linear default is %s (%d), expected 0\n",
			gl_menu_linear.string, gl_menu_linear.integer);
		return 3;
	}

	/* 2. Out of the box, all three UI fonts point-sample; conback stays linear. */
	assert_nearest(char_texture.texnum);
	assert_nearest(char_smalltexture.texnum);
	assert_nearest(char_menufonttexture.texnum);
	assert_linear(conback);

	/* 3. Players upgrading from 0.8.1.12 with archived gl_menu_linear "-1" in
	 *    config.cfg still get crisp GL_NEAREST on menufont. */
	gl_menu_linear.integer = -1;
	Draw_UIFilter_f(&gl_menu_linear);
	assert_nearest(char_texture.texnum);
	assert_nearest(char_smalltexture.texnum);
	assert_nearest(char_menufonttexture.texnum);

	/* 4. Explicit gl_menu_linear "1" opts into smoothing for all UI fonts. */
	gl_menu_linear.integer = 1;
	Draw_UIFilter_f(&gl_menu_linear);
	assert_linear(char_texture.texnum);
	assert_linear(char_smalltexture.texnum);
	assert_linear(char_menufonttexture.texnum);

	/* 5. External replacement packs (r_texture_external_hud 1) also point-sample
	 *    gfx/menu/bigfont2 at both 0 and -1, and smooth at 1. */
	gl_menu_linear.integer = -1;
	Draw_UIFilter_f(&gl_menu_linear);
	r_texture_external_hud.integer = 1;
	Draw_ApplyExternalFonts();
	assert(char_menufonttexture.texnum != char_menufonttexture_lmp.texnum);
	assert_nearest(char_menufonttexture.texnum);
	assert_linear(conback);

	gl_menu_linear.integer = 0;
	Draw_UIFilter_f(&gl_menu_linear);
	assert_nearest(char_menufonttexture.texnum);

	gl_menu_linear.integer = 1;
	Draw_UIFilter_f(&gl_menu_linear);
	assert_linear(char_menufonttexture.texnum);

	return 0;
}
"""

MUTANTS = [
    (
        "gl_menu_linear default reverts to -1",
        3,
        'static cvar_t\tgl_menu_linear = {"gl_menu_linear", "0", CVAR_ARCHIVE};',
        'static cvar_t\tgl_menu_linear = {"gl_menu_linear", "-1", CVAR_ARCHIVE};',
    ),
    (
        "Draw_Init loads menufont with TEX_LINEAR",
        2,
        'char_menufonttexture = Draw_LoadFont ("menufont", p->data, p->width, p->height, TEX_NEAREST);',
        'char_menufonttexture = Draw_LoadFont ("menufont", p->data, p->width, p->height, TEX_LINEAR);',
    ),
    (
        "Draw_ApplyExternalFonts loads external bigfont2 with TEX_LINEAR",
        2,
        'char_menufonttexture = Draw_ExternalFont ("gfx/menu/bigfont2", char_menufonttexture_lmp,\n'
        '\t\t\t\t\t\t  TEX_UI_FONT|TEX_NEAREST|TEX_UNCOMPRESSED);',
        'char_menufonttexture = Draw_ExternalFont ("gfx/menu/bigfont2", char_menufonttexture_lmp,\n'
        '\t\t\t\t\t\t  TEX_UI_FONT|TEX_LINEAR|TEX_UNCOMPRESSED);',
    ),
]


def build_and_run(cc: str, work: Path) -> subprocess.CompletedProcess:
    src = work / "harness.c"
    exe = work / "harness"
    fallback_gl = work / "fallback_inc" / "GL"
    fallback_gl.mkdir(parents=True, exist_ok=True)
    (fallback_gl / "gl.h").write_text("#include <SDL3/SDL_opengl.h>\n")
    src.write_text(HARNESS)
    cmd = [
        cc, "-std=gnu11",
        "-DGLQUAKE", "-DSDLQUAKE", "-DGL_DLSYM", "-DNO_SPLASHES",
        f"-I{work}",
        f"-I{ROOT / 'engine/hexen2'}",
        f"-I{ROOT / 'engine/h2shared'}",
        f"-I{ROOT / 'common'}",
        f"-I{ROOT / 'oslibs/windows/SDL3/include'}",
        "-idirafter", str(work / "fallback_inc"),
        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-o", str(exe), str(src), "-lm",
    ]
    subprocess.run(cmd, check=True)
    return subprocess.run([str(exe)], capture_output=True, text=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-mutants", action="store_true")
    args = ap.parse_args()

    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("FAIL: no C compiler found on PATH", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        # The sampler test needs GL declarations, not a host OpenGL SDK.
        (work / "GL").mkdir()
        (work / "GL/gl.h").write_text("#include <SDL3/SDL_opengl.h>\n")
        baseline = build_and_run(cc, work)
        if baseline.returncode:
            sys.stderr.write(baseline.stderr)
            print("FAIL: real tree failed menufont filtering test", file=sys.stderr)
            return 1

        caught = 0
        if not args.no_mutants:
            # The quoted include in harness.c finds this private copy first.
            original = (ROOT / "engine/h2shared/gl_draw.c").read_text()
            for desc, expected, old, new in MUTANTS:
                if original.count(old) != 1:
                    print(f"FAIL: expected one mutation site: {desc}", file=sys.stderr)
                    return 1
                (work / "gl_draw.c").write_text(original.replace(old, new))
                result = build_and_run(cc, work)
                if result.returncode != expected:
                    sys.stderr.write(result.stderr)
                    print(f"FAIL: {desc}: expected exit {expected}, got {result.returncode}",
                          file=sys.stderr)
                    return 1
                caught += 1

    suffix = "" if args.no_mutants else f"; {caught} mutants caught"
    print(f"PASS menufont point-sampling (#3630){suffix}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
