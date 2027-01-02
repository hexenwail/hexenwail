#!/usr/bin/env python3
"""HDR lightmaps: BSPX LIGHTING_E5BGR9, GL_RGB9_E5 & GL_RGBA16F (#1304 L5).

Verifies:
  1. Standalone C unit + ASan/UBSan + float-cast-overflow + 2000-case fuzz suite
     (engine/tests/hdr_lightmap_test.c):
     - r_lightmap_format parsing & resolution across Desktop GL / GLES3 / SDL_GPU
       (AUTO keeps non-HDR maps RGBA8, selects RGB9_E5 on GL/GLES3 and RGBA16F
       on SDL_GPU; explicit rgb9e5/rgba16f/rgba8 overrides work as specified);
     - E5BGR9 pack/unpack reference vectors, rounding carry, dark precision,
       NaN/Inf/negative sanitization, 2000 random HDR triples and 2000 arbitrary
       32-bit bit patterns;
     - IEEE 754 binary16 (RGBA16F) pack/unpack including subnormals and max clamp;
     - LM_HDR_SamplesFit overflow bounds and unaligned little-endian word copy.
  2. Real gl_model.c Mod_LoadHDRLighting lifted out against the real Rust BSPX
     reader under ASan/UBSan on exact-sized heap BSPs:
     - valid LIGHTING_E5BGR9 (alone, alongside LUMP_LIGHTING, or alongside
       RGBLIGHTING) populates aligned lightdata_hdr words;
     - sample-count mismatch, truncated lump, non-multiple-of-4 lump, or
       gl_coloredlight 0 with native white leaves lightdata_hdr NULL;
     - invalid LIGHTING_E5BGR9 beside RGBLIGHTING prints a warning.
  3. Real gl_rlight.c InterpolateLightmap integration:
     - R_LightPointColor on an HDR surface returns unclamped floating-point
       lighting (e.g. (4.0, 2.0, 0.5) -> (512, 256, 64)) with bilinear filtering
       and multi-style scaling;
     - non-HDR surfaces keep the exact 8-bit integer path.
  4. Real gl_rsurf.c LM_BuildHDRLightMap + LM_AddDynamicLightsHDR + LM_FillGutter:
     - RGB9_E5 (4 Bpp) and RGBA16F (8 Bpp) pack identity (1.0) and overbright
       HDR (8.0, 2.0, 0.25) with gl_overbright 1 (0.5x pre-scale) and 0 (1.0x),
       multi-style accumulation, gutter replication, gl_coloredlight 0 greyscale,
       r_fullbright 1, and additive + dark CPU dynamic lights.
  5. Structural wiring pins across gl_model.h, gl_model.c, cl_brush.h, glquake.h,
     gl_rmisc.c, gl_rsurf.c, gl_rlight.c, world_dlight.inc, and extended.yml.
  6. Mutation testing across all touched files.

    python3 tools/test_hdr_lightmaps.py
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from test_bspx import block, build_readers, BSPX, BSPXH, Fail, ASAN_ENV  # noqa: E402

HDR_H = "engine/h2shared/lm_hdr.h"
GL_MOD_H = "engine/h2shared/gl_model.h"
GL_MOD_C = "engine/h2shared/gl_model.c"
CL_BRUSH_H = "engine/h2shared/cl_brush.h"
GLQUAKE_H = "engine/h2shared/glquake.h"
GL_RMISC_C = "engine/hexen2/gl_rmisc.c"
GL_RSURF_C = "engine/hexen2/gl_rsurf.c"
GL_RLIGHT_C = "engine/h2shared/gl_rlight.c"
WDLIGHT_INC = "engine/shaders/world_dlight.inc"
TEST_C = "engine/tests/hdr_lightmap_test.c"
EXTENDED = ".github/workflows/extended.yml"

FILES = (BSPX, BSPXH, HDR_H, GL_MOD_H, GL_MOD_C, CL_BRUSH_H, GLQUAKE_H,
         GL_RMISC_C, GL_RSURF_C, GL_RLIGHT_C, WDLIGHT_INC, TEST_C, EXTENDED)

SAN = ["-fsanitize=address,undefined,float-cast-overflow", "-fno-sanitize-recover=all"]


def read(rel):
    return (ROOT / rel).read_text()


def expect(cond, msg):
    if not cond:
        raise Fail(msg)


def run(cmd, label, env=None):
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if r.returncode:
        raise Fail("%s:\n%s\n%s" % (label, r.stdout[-1500:], r.stderr[-2000:]))
    return r.stdout


def check_unit(cc, td, texts):
    d = Path(td) / "unit"
    d.mkdir(parents=True, exist_ok=True)
    (d / "lm_hdr.h").write_text(texts[HDR_H])
    (d / "hdr_lightmap_test.c").write_text(texts[TEST_C])
    exe = d / "hdr_lightmap_test"
    run([cc, "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror"] + SAN +
        ["-I", str(d), "-o", str(exe), str(d / "hdr_lightmap_test.c"), "-lm"],
        "does not build: hdr_lightmap_test.c")
    out = run([str(exe)], "hdr_lightmap_test.c", ASAN_ENV)
    expect("ok" in out, "hdr_lightmap_test.c did not print ok:\n" + out)


LOADER_SHIM = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bspx.h"
#include "lm_hdr.h"

typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
typedef struct { int fileofs, filelen; } lump_t;
typedef struct {
	char name[64];
	byte *lightdata;
	unsigned int *lightdata_hdr;
	qboolean haslit;
} qmodel_t;
static struct { int integer; } gl_coloredlight = {1};
static qmodel_t model, *loadmodel = &model;
static bspx_t mod_bspx;
static long mod_lightsamples;
static char printed[4096];

static void Con_Printf (const char *fmt, ...)
{
	va_list a;
	va_start (a, fmt);
	vsnprintf (printed + strlen (printed), sizeof(printed) - strlen (printed), fmt, a);
	va_end (a);
}
#define Con_Diagf(...) ((void)0)
static void *Hunk_AllocName (int size, const char *name) { (void)name; return calloc (1, (size_t)size); }
"""

LOADER_DRIVER = r"""
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf (stderr, "LOADER FAIL %d: ", __LINE__); fprintf (stderr, __VA_ARGS__); fprintf (stderr, "\n"); fails++; } } while (0)

static unsigned char *make_bsp (int monolen, const char *l1, const void *d1, int s1,
				const char *l2, const void *d2, int s2, long *out_len)
{
	int nlumps = (l1 ? 1 : 0) + (l2 ? 1 : 0);
	long p = 124;
	long d, total;
	unsigned char *buf;

	if (monolen > 0) p += monolen;
	p = (p + 3) & ~3L;
	d = p;
	total = d + (nlumps ? 8 + 32 * nlumps + s1 + s2 : 0);
	buf = (unsigned char *) calloc (1, (size_t)total);
	buf[0] = 29;
	if (monolen > 0)
	{
		int ofs = 124;
		memcpy (buf + 4 + 8 * 8, &ofs, 4);
		memcpy (buf + 4 + 8 * 8 + 4, &monolen, 4);
	}
	if (nlumps)
	{
		unsigned int cnt = (unsigned int)nlumps;
		long data_ofs = d + 8 + 32 * nlumps;
		int idx = 0;
		memcpy (buf + d, "BSPX", 4);
		memcpy (buf + d + 4, &cnt, 4);
		if (l1)
		{
			unsigned char *e = buf + d + 8 + 32 * idx++;
			unsigned int o = (unsigned int)data_ofs, sz = (unsigned int)s1;
			strncpy ((char *)e, l1, 24);
			memcpy (e + 24, &o, 4);
			memcpy (e + 28, &sz, 4);
			if (s1 > 0) memcpy (buf + data_ofs, d1, (size_t)s1);
			data_ofs += s1;
		}
		if (l2)
		{
			unsigned char *e = buf + d + 8 + 32 * idx++;
			unsigned int o = (unsigned int)data_ofs, sz = (unsigned int)s2;
			strncpy ((char *)e, l2, 24);
			memcpy (e + 24, &o, 4);
			memcpy (e + 28, &sz, 4);
			if (s2 > 0) memcpy (buf + data_ofs, d2, (size_t)s2);
			data_ofs += s2;
		}
	}
	*out_len = total;
	return buf;
}

static void run_case (unsigned char *buf, long len, int monolen, long samples, int colored)
{
	int lumps[30];
	lump_t l;
	static byte dummy_light[64];

	memcpy (lumps, buf + 4, sizeof(lumps));
	BSPX_Setup (&mod_bspx, buf, len, lumps, 15);
	l.fileofs = monolen ? 124 : 0;
	l.filelen = monolen;
	strcpy (model.name, "maps/hdrtest.bsp");
	model.lightdata = samples > 0 ? dummy_light : NULL;
	model.lightdata_hdr = (unsigned int *)0x1;	/* sentinel: must be cleared */
	model.haslit = false;
	mod_lightsamples = samples;
	gl_coloredlight.integer = colored;
	printed[0] = 0;
	Mod_LoadHDRLighting (&l);
}

int main (void)
{
	uint32_t w[3];
	unsigned char packed[12], rgb[9] = {0};
	unsigned char *buf;
	long len;

	w[0] = LM_HDR_PackE5BGR9 (1.0f, 0.5f, 0.25f);
	w[1] = LM_HDR_PackE5BGR9 (4.0f, 2.0f, 0.5f);
	w[2] = LM_HDR_PackE5BGR9 (16.0f, 0.125f, 0.0f);
	memcpy (packed, w, 12);

	/* 1. Valid LIGHTING_E5BGR9 with matching mono lump */
	buf = make_bsp (3, "LIGHTING_E5BGR9", packed, 12, NULL, NULL, 0, &len);
	run_case (buf, len, 3, 3, 1);
	CHECK (model.lightdata_hdr != NULL && model.haslit, "valid HDR loaded");
	CHECK (model.lightdata_hdr[0] == w[0] && model.lightdata_hdr[1] == w[1] && model.lightdata_hdr[2] == w[2],
	       "HDR words match");
	free (model.lightdata_hdr);
	free (buf);

	/* 2. Valid LIGHTING_E5BGR9 alongside RGBLIGHTING */
	buf = make_bsp (3, "RGBLIGHTING", rgb, 9, "LIGHTING_E5BGR9", packed, 12, &len);
	run_case (buf, len, 3, 3, 1);
	CHECK (model.lightdata_hdr != NULL && model.lightdata_hdr[1] == w[1], "HDR loaded beside RGBLIGHTING");
	free (model.lightdata_hdr);
	free (buf);

	/* 3. -novanilla (monolen == 0) with gl_coloredlight == 0 still loads HDR */
	buf = make_bsp (0, "LIGHTING_E5BGR9", packed, 12, NULL, NULL, 0, &len);
	run_case (buf, len, 0, 3, 0);
	CHECK (model.lightdata_hdr != NULL && model.lightdata_hdr[2] == w[2], "novanilla HDR loaded");
	free (model.lightdata_hdr);
	free (buf);

	/* 4. gl_coloredlight == 0 with native mono lump skips HDR */
	buf = make_bsp (3, "LIGHTING_E5BGR9", packed, 12, NULL, NULL, 0, &len);
	run_case (buf, len, 3, 3, 0);
	CHECK (model.lightdata_hdr == NULL, "gl_coloredlight 0 with mono skips HDR");
	free (buf);

	/* 5. Sample count mismatch (monolen 0, mod_lightsamples 4 vs 3 HDR samples) rejected */
	buf = make_bsp (0, "LIGHTING_E5BGR9", packed, 12, NULL, NULL, 0, &len);
	run_case (buf, len, 0, 4, 1);
	CHECK (model.lightdata_hdr == NULL && strstr (printed, "expected 4"), "sample mismatch rejected: %s", printed);
	free (buf);

	/* 6. Truncated / non-multiple-of-4 lump beside RGBLIGHTING warns and rejects */
	buf = make_bsp (3, "RGBLIGHTING", rgb, 9, "LIGHTING_E5BGR9", packed, 11, &len);
	run_case (buf, len, 3, 3, 1);
	CHECK (model.lightdata_hdr == NULL && strstr (printed, "invalid BSPX LIGHTING_E5BGR9"),
	       "truncated HDR beside RGB warned: %s", printed);
	free (buf);

	/* 7. No LIGHTING_E5BGR9 lump -> NULL and silent */
	buf = make_bsp (3, "RGBLIGHTING", rgb, 9, NULL, NULL, 0, &len);
	run_case (buf, len, 3, 3, 1);
	CHECK (model.lightdata_hdr == NULL && printed[0] == 0, "no HDR lump stays NULL");
	free (buf);

	/* 8. No lightdata -> NULL */
	buf = make_bsp (3, "LIGHTING_E5BGR9", packed, 12, NULL, NULL, 0, &len);
	run_case (buf, len, 3, 0, 1);
	CHECK (model.lightdata_hdr == NULL, "no lightdata stays NULL");
	free (buf);

	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def check_loader(cc, td, texts):
    d = Path(td) / "loader"
    d.mkdir(parents=True, exist_ok=True)
    (d / "bspx.h").write_text(texts[BSPXH])
    (d / "lm_hdr.h").write_text(texts[HDR_H])
    fn = block(texts[GL_MOD_C], "static void Mod_LoadHDRLighting (", GL_MOD_C)
    (d / "drv.c").write_text(LOADER_SHIM + fn + LOADER_DRIVER)
    exe = d / "drv"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN +
        ["-I", str(d), "-o", str(exe), str(d / "drv.c"), *build_readers(d, {BSPX: texts[BSPX]}), "-lm"],
        "does not build: Mod_LoadHDRLighting")
    out = run([str(exe)], "Mod_LoadHDRLighting", ASAN_ENV)
    expect("ok" in out, "Mod_LoadHDRLighting:\n" + out)


RLIGHT_INTEGRATION = r"""
#include "../h2shared/gl_rlight.c"

client_state_t cl;
cvar_t r_fullbright;
int d_lightstylevalue[256];

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf (stderr, "RLIGHT FAIL %d: ", __LINE__); fprintf (stderr, __VA_ARGS__); fprintf (stderr, "\n"); fails++; } } while (0)

static qmodel_t world;
static mnode_t node0, air = {.contents = CONTENTS_EMPTY};
static msurface_t floor_surf;
static mtexinfo_t tex = {.vecs = {{1, 0, 0, 0}, {0, 1, 0, 0}}};
static mplane_t floor_plane = {.normal = {0, 0, 1}, .type = PLANE_Z, .dist = 0.0f};
static byte floor_ldr[2 * 2 * 3] = {
	255, 255, 64,   255, 255, 64,
	255, 255, 64,   255, 255, 64
};
static unsigned int floor_hdr[2 * 2 * 2];	/* 2x2 luxels, 2 styles */

int main (void)
{
	lightcache_t cache;
	vec3_t p0 = {0.0f, 0.0f, 32.0f};
	vec3_t pmid = {8.0f, 8.0f, 32.0f};
	int i;

	for (i = 0; i < 256; i++)
		d_lightstylevalue[i] = 256;
	d_lightstylevalue[1] = 128;	/* 0.5x */

	/* Style 0: corner (0,0)=(4, 2, 0.5), other corners=(8, 4, 1) */
	floor_hdr[0] = LM_HDR_PackE5BGR9 (4.0f, 2.0f, 0.5f);
	floor_hdr[1] = LM_HDR_PackE5BGR9 (8.0f, 4.0f, 1.0f);
	floor_hdr[2] = LM_HDR_PackE5BGR9 (8.0f, 4.0f, 1.0f);
	floor_hdr[3] = LM_HDR_PackE5BGR9 (8.0f, 4.0f, 1.0f);
	/* Style 1: uniform (2, 0, 0) * 0.5 = (+1, 0, 0) -> +128 in R_LightPointColor units */
	for (i = 4; i < 8; i++)
		floor_hdr[i] = LM_HDR_PackE5BGR9 (2.0f, 0.0f, 0.0f);

	node0.plane = &floor_plane;
	node0.children[0] = node0.children[1] = &air;
	node0.firstsurface = 0;
	node0.numsurfaces = 1;

	floor_surf.plane = &floor_plane;
	floor_surf.texinfo = &tex;
	floor_surf.texturemins[0] = 0;
	floor_surf.texturemins[1] = 0;
	floor_surf.extents[0] = 16;
	floor_surf.extents[1] = 16;
	floor_surf.samples = floor_ldr;
	floor_surf.samples_hdr = floor_hdr;
	floor_surf.styles[0] = 0;
	floor_surf.styles[1] = 255;

	world.nodes = &node0;
	world.surfaces = &floor_surf;
	world.numsurfaces = 1;
	world.lightdata = floor_ldr;
	world.lightdata_hdr = floor_hdr;
	cl.worldmodel = &world;

	/* Single-style HDR sample at (0,0): (4, 2, 0.5) * 128 = (512, 256, 64) */
	memset (&cache, 0, sizeof(cache));
	R_LightPointColor (p0, &cache);
	CHECK (fabsf (lightcolor[0] - 512.0f) < 1.0f &&
	       fabsf (lightcolor[1] - 256.0f) < 1.0f &&
	       fabsf (lightcolor[2] - 64.0f) < 1.0f,
	       "HDR corner: got (%g %g %g) want (512 256 64)",
	       lightcolor[0], lightcolor[1], lightcolor[2]);

	/* Bilinear center (8,8): average of (4,2,0.5) + 3*(8,4,1) = (7, 3.5, 0.875) * 128 = (896, 448, 112) */
	memset (&cache, 0, sizeof(cache));
	R_LightPointColor (pmid, &cache);
	CHECK (fabsf (lightcolor[0] - 896.0f) < 2.0f &&
	       fabsf (lightcolor[1] - 448.0f) < 2.0f &&
	       fabsf (lightcolor[2] - 112.0f) < 2.0f,
	       "HDR bilinear: got (%g %g %g) want (896 448 112)",
	       lightcolor[0], lightcolor[1], lightcolor[2]);

	/* Multi-style HDR: style 1 adds +128 to R -> (640, 256, 64) at (0,0) */
	floor_surf.styles[1] = 1;
	floor_surf.styles[2] = 255;
	memset (&cache, 0, sizeof(cache));
	R_LightPointColor (p0, &cache);
	CHECK (fabsf (lightcolor[0] - 640.0f) < 1.0f &&
	       fabsf (lightcolor[1] - 256.0f) < 1.0f &&
	       fabsf (lightcolor[2] - 64.0f) < 1.0f,
	       "HDR multi-style: got (%g %g %g) want (640 256 64)",
	       lightcolor[0], lightcolor[1], lightcolor[2]);

	/* Non-HDR fallback (samples_hdr == NULL) returns clamped 8-bit (255, 255, 64) */
	floor_surf.samples_hdr = NULL;
	floor_surf.styles[1] = 255;
	memset (&cache, 0, sizeof(cache));
	R_LightPointColor (p0, &cache);
	CHECK (fabsf (lightcolor[0] - 255.0f) < 1.0f &&
	       fabsf (lightcolor[1] - 255.0f) < 1.0f &&
	       fabsf (lightcolor[2] - 64.0f) < 1.0f,
	       "LDR fallback: got (%g %g %g) want (255 255 64)",
	       lightcolor[0], lightcolor[1], lightcolor[2]);

	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def check_rlight(cc, td, texts):
    d = Path(td) / "rlight"
    h2 = d / "h2shared"
    tst = d / "tests"
    h2.mkdir(parents=True, exist_ok=True)
    tst.mkdir(parents=True, exist_ok=True)
    # Reuse the minimal header stubs from engine/tests/lightprobe_test.c's harness
    for src in (ROOT / "engine/tests/stub_gl_rlight").glob("*") if (ROOT / "engine/tests/stub_gl_rlight").exists() else []:
        pass
    # Build minimal stub headers (identical shape to test_bspx_lightgrid.py)
    (h2 / "quakedef.h").write_text(r"""
#ifndef QUAKEDEF_H
#define QUAKEDEF_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
typedef float vec_t;
typedef vec_t vec3_t[3];
#define true 1
#define false 0
#define MAXLIGHTMAPS 4
#define MAX_DLIGHTS 128
#define SURF_DRAWTILED 0x20
#define SURF_DRAWSKY 4
#define SURF_DRAWTURB 0x10
#define SURF_PLANEBACK 2
#define CONTENTS_EMPTY -1
#define CONTENTS_SOLID -2
#define CONTENTS_SKY -6
#define PLANE_Z 2
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define VectorCopy(a,b) do { (b)[0]=(a)[0]; (b)[1]=(a)[1]; (b)[2]=(a)[2]; } while (0)
#define VectorAdd(a,b,c) do { (c)[0]=(a)[0]+(b)[0]; (c)[1]=(a)[1]+(b)[1]; (c)[2]=(a)[2]+(b)[2]; } while (0)
static int VectorCompare (const vec3_t a, const vec3_t b) { return a[0]==b[0] && a[1]==b[1] && a[2]==b[2]; }
#define CVAR_ARCHIVE 1
typedef struct { const char *name; const char *string; int flags; float value; int integer; } cvar_t;
typedef struct { int surfidx; vec3_t pos; vec3_t spot; int ds, dt; } lightcache_t;
typedef struct { int size[2]; int shift; int decoupled; float vecs[2][4]; } msurflm_t;
#define SURF_LMWIDTH(s) ((s)->lm ? (s)->lm->size[0] : (((s)->extents[0] >> 4) + 1))
#define SURF_LMHEIGHT(s) ((s)->lm ? (s)->lm->size[1] : (((s)->extents[1] >> 4) + 1))
typedef struct glpoly_s { struct glpoly_s *next; int numverts; float mins[3], maxs[3]; float verts[1][7]; } glpoly_t;
typedef struct { vec3_t normal; float dist; byte type; } mplane_t;
typedef struct { float vecs[2][4]; } mtexinfo_t;
typedef struct msurface_s {
	mplane_t *plane;
	int flags;
	mtexinfo_t *texinfo;
	int texturemins[2], extents[2];
	const msurflm_t *lm;
	glpoly_t *polys;
	byte styles[MAXLIGHTMAPS];
	byte *samples;
	unsigned int *samples_hdr;
	int dlightframe;
	unsigned int dlightbits[4];
} msurface_t;
typedef struct mnode_s {
	int contents;
	mplane_t *plane;
	struct mnode_s *children[2];
	unsigned int firstsurface, numsurfaces;
} mnode_t;
typedef struct bspxlightgrid_s bspxlightgrid_t;
typedef struct {
	mnode_t *nodes;
	msurface_t *surfaces;
	int numsurfaces, firstmodelsurface, nummodelsurfaces;
	byte *lightdata;
	unsigned int *lightdata_hdr;
	bspxlightgrid_t *lightgrid;
} qmodel_t;
typedef struct { qmodel_t *worldmodel; double time; } client_state_t;
typedef struct { vec3_t origin; float radius, minlight, die; vec3_t color; qboolean dark; } dlight_t;
typedef struct entity_s { vec3_t origin; } entity_t;
extern client_state_t cl;
extern cvar_t r_fullbright;
extern int d_lightstylevalue[256];
static dlight_t cl_dlights[MAX_DLIGHTS];
static struct { vec3_t vieworg, viewangles; float fov_x, fov_y; } r_refdef;
static struct { int integer; } gl_flashblend, r_dynamic, r_dlight_occlusion;
static int r_framecount = 1;
static void AngleVectors (vec3_t a, vec3_t f, vec3_t r, vec3_t u) { (void)a; (void)f; (void)r; (void)u; }
#define R_BuildFrustum(...) ((void)0)
#define R_DrawDlight(...) ((void)0)
#define R_RenderDlights(...) ((void)0)
#define GL_ImmBegin() ((void)0)
#define GL_ImmEnd(...) ((void)0)
#define GL_ImmColor4f(...) ((void)0)
#define GL_ImmVertex3f(...) ((void)0)
#define GL_ImmTexCoord2f(...) ((void)0)
#define R_UseProgram(...) ((void)0)
#define R_SetBlending(...) ((void)0)
#define R_SetDepthMask(...) ((void)0)
#define R_SetUniforms(...) ((void)0)
#define R_FlushUniforms() ((void)0)
#define R_SetFog(...) ((void)0)
#define R_SetAlphaMask(...) ((void)0)
#define R_SetMVP(...) ((void)0)
#define R_SetModel(...) ((void)0)
#define R_SetEyePos(...) ((void)0)
#define R_BindTextureSlot(...) ((void)0)
#define R_LightCluster_ShadesWorld() 0
#define R_Coronas_Active() 0
#define R_DlightVis_Surface(l, s) 1
#define R_DlightMark_Shared(...) ((void)0)
#define DLIGHTBIT_SET(b, i) ((void)0)
#define DLIGHT_PLANE_EPSILON 2.0f
static vec3_t vup, vright, vpn, r_origin;
static int gl_solid_white_texture;
typedef struct { int program; } glprogram_t;
static glprogram_t gl_shader_color;
static void *gl_mvp_matrix;
#define R_MatrixGetMVP() gl_mvp_matrix
#endif
""")
    for empty in ("gl_shader.h", "gl_pipeline.h", "gl_vbo.h", "gl_lightcluster.h",
                  "r_dlightvis.h", "r_dlightmark.h", "gl_coronas.h"):
        (h2 / empty).write_text("/* stub */\n")
    (h2 / "gl_lightprobe.h").write_text(read("engine/h2shared/gl_lightprobe.h"))
    (h2 / "bspx_lightgrid.h").write_text(read("engine/h2shared/bspx_lightgrid.h"))
    (h2 / "lm_hdr.h").write_text(texts[HDR_H])
    (h2 / "gl_rlight.c").write_text(texts[GL_RLIGHT_C])
    # Trim top dlight rendering portion of gl_rlight.c? No, check_rlight only needs stubs for R_RenderDlights
    # Wrap gl_rlight.c by compiling just InterpolateLightmap + R_LightPointColor with real gl_rlight.c
    src = texts[GL_RLIGHT_C]
    cut = src.index("vec3_t\t\t\tlightspot;")
    trimmed = '#include "quakedef.h"\n#include "gl_lightprobe.h"\n#include "bspx_lightgrid.h"\n#include "lm_hdr.h"\n' \
              'cvar_t r_lightgrid = {"r_lightgrid", "1", CVAR_ARCHIVE};\n' + src[cut:]
    (h2 / "gl_rlight.c").write_text(trimmed)
    (tst / "drv.c").write_text(RLIGHT_INTEGRATION)
    exe = d / "rlight_drv"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN +
        ["-I", str(h2), "-o", str(exe), str(tst / "drv.c"), "-lm"],
        "does not build: gl_rlight.c HDR integration")
    out = run([str(exe)], "gl_rlight.c HDR integration", ASAN_ENV)
    expect("ok" in out, "gl_rlight.c HDR integration:\n" + out)


BUILDER_SHIM = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lm_hdr.h"

typedef unsigned char byte;
typedef int qboolean;
typedef float vec3_t[3];
#define true 1
#define false 0
#define MAXLIGHTMAPS 4
#define MAX_DLIGHTS 128
#define DLIGHTBITS_WORDS ((MAX_DLIGHTS + 31) / 32)
#define DLIGHT_PLANE_EPSILON 2.0f
#define SURF_PLANEBACK 2
#define SURF_DRAWTURB 0x10
#define BLOCK_WIDTH 16
#define BLOCK_HEIGHT 16
#define LM_GUTTER 2
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
static int R_FirstDlightBit (unsigned int v) { return __builtin_ctz (v); }

typedef struct { int size[2]; int shift; int decoupled; float vecs[2][4]; float unitsper[2]; } msurflm_t;
#define SURF_LMWIDTH(s) ((s)->lm ? (s)->lm->size[0] : (((s)->extents[0] >> 4) + 1))
#define SURF_LMHEIGHT(s) ((s)->lm ? (s)->lm->size[1] : (((s)->extents[1] >> 4) + 1))
typedef struct { vec3_t normal; float dist; } mplane_t;
typedef struct { float vecs[2][4]; } mtexinfo_t;
typedef struct msurface_s {
	mplane_t *plane;
	int flags;
	mtexinfo_t *texinfo;
	int texturemins[2], extents[2];
	const msurflm_t *lm;
	byte styles[MAXLIGHTMAPS];
	int cached_light[MAXLIGHTMAPS];
	qboolean cached_dlight;
	int dlightframe;
	unsigned int dlightbits[DLIGHTBITS_WORDS];
	byte *samples;
	unsigned int *samples_hdr;
} msurface_t;
typedef struct { byte *lightdata; } qmodel_t;
static qmodel_t world;
static struct { qmodel_t *worldmodel; } cl = { &world };
typedef struct { vec3_t origin; float radius, minlight; vec3_t color; qboolean dark; } dlight_t;
static dlight_t cl_dlights[MAX_DLIGHTS];
static int d_lightstylevalue[256];
static int r_framecount = 1;
static struct { int integer; } gl_overbright = {1}, gl_coloredlight = {1}, r_fullbright = {0},
	r_dynamic = {1}, r_dlight_occlusion = {0};
static qboolean lm_gpu_styles = false;
static int lm_active_fmt = LM_HDR_FMT_RGB9_E5;
static int lightmap_bytes = 4;
static float *blocklightshdr;
#define Sys_Error(...) abort()
static qboolean R_DlightSurfaceOrigin (const msurface_t *s, int l, const vec3_t w, vec3_t o)
{ (void)s; (void)l; o[0]=w[0]; o[1]=w[1]; o[2]=w[2]; return true; }
"""

BUILDER_DRIVER = r"""
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf (stderr, "BUILDER FAIL %d: ", __LINE__); fprintf (stderr, __VA_ARGS__); fprintf (stderr, "\n"); fails++; } } while (0)

int main (void)
{
	mplane_t plane = {{0, 0, 1}, 0};
	mtexinfo_t tex = {{{1, 0, 0, 0}, {0, 1, 0, 0}}};
	msurface_t surf;
	byte dummy_light[16] = {128, 64, 32, 128, 64, 32, 128, 64, 32, 128, 64, 32};
	unsigned int hdr_samples[2 * 2 * 2];	/* 2x2 luxels, 2 styles */
	byte buf[BLOCK_WIDTH * BLOCK_HEIGHT * 8];
	byte *block;
	float rgb[3];
	uint32_t w;
	uint16_t h4[4];
	int i;

	for (i = 0; i < 256; i++)
		d_lightstylevalue[i] = 256;
	d_lightstylevalue[1] = 128;	/* 0.5x */
	world.lightdata = dummy_light;

	/* Style 0: (8, 2, 0.25), Style 1: (4, 2, 0.5) * 0.5 = (2, 1, 0.25) => sum (10, 3, 0.5) */
	for (i = 0; i < 4; i++)
	{
		hdr_samples[i] = LM_HDR_PackE5BGR9 (8.0f, 2.0f, 0.25f);
		hdr_samples[4 + i] = LM_HDR_PackE5BGR9 (4.0f, 2.0f, 0.5f);
	}

	memset (&surf, 0, sizeof(surf));
	surf.plane = &plane;
	surf.texinfo = &tex;
	surf.extents[0] = 16;
	surf.extents[1] = 16;
	surf.styles[0] = 0;
	surf.styles[1] = 1;
	surf.styles[2] = 255;
	surf.samples = dummy_light;
	surf.samples_hdr = hdr_samples;

	/* 1. RGB9_E5 with gl_overbright=1: stores 0.5x = (5, 1.5, 0.25) + gutter */
	lm_active_fmt = LM_HDR_FMT_RGB9_E5;
	lightmap_bytes = 4;
	gl_overbright.integer = 1;
	memset (buf, 0, sizeof(buf));
	block = buf + (LM_GUTTER * BLOCK_WIDTH + LM_GUTTER) * 4;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 4);
	memcpy (&w, block, 4);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (fabsf (rgb[0] - 5.0f) < 0.05f && fabsf (rgb[1] - 1.5f) < 0.05f && fabsf (rgb[2] - 0.25f) < 0.05f,
	       "RGB9_E5 ob=1: got (%g %g %g) want (5 1.5 0.25)", rgb[0], rgb[1], rgb[2]);
	/* Gutter texel (-1, -1) replicated */
	memcpy (&w, block - BLOCK_WIDTH * 4 - 4, 4);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (fabsf (rgb[0] - 5.0f) < 0.05f, "RGB9_E5 gutter got %g", rgb[0]);

	/* 2. RGB9_E5 with gl_overbright=0: stores 1.0x = (10, 3, 0.5) */
	gl_overbright.integer = 0;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 4);
	memcpy (&w, block, 4);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (fabsf (rgb[0] - 10.0f) < 0.1f && fabsf (rgb[1] - 3.0f) < 0.1f && fabsf (rgb[2] - 0.5f) < 0.1f,
	       "RGB9_E5 ob=0: got (%g %g %g) want (10 3 0.5)", rgb[0], rgb[1], rgb[2]);

	/* 3. RGBA16F (8 Bpp) with gl_overbright=1: stores (5, 1.5, 0.25, 1.0) + gutter */
	lm_active_fmt = LM_HDR_FMT_RGBA16F;
	lightmap_bytes = 8;
	gl_overbright.integer = 1;
	memset (buf, 0, sizeof(buf));
	block = buf + (LM_GUTTER * BLOCK_WIDTH + LM_GUTTER) * 8;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 8);
	memcpy (h4, block, 8);
	CHECK (fabsf (LM_HDR_HalfToFloat (h4[0]) - 5.0f) < 0.02f &&
	       fabsf (LM_HDR_HalfToFloat (h4[1]) - 1.5f) < 0.02f &&
	       fabsf (LM_HDR_HalfToFloat (h4[2]) - 0.25f) < 0.02f &&
	       LM_HDR_HalfToFloat (h4[3]) == 1.0f,
	       "RGBA16F ob=1: got (%g %g %g %g)",
	       LM_HDR_HalfToFloat (h4[0]), LM_HDR_HalfToFloat (h4[1]),
	       LM_HDR_HalfToFloat (h4[2]), LM_HDR_HalfToFloat (h4[3]));
	memcpy (h4, block - BLOCK_WIDTH * 8 - 8, 8);
	CHECK (fabsf (LM_HDR_HalfToFloat (h4[0]) - 5.0f) < 0.02f, "RGBA16F gutter");

	/* 4. CPU dynamic light adds above 2.0 in HDR; dark light subtracts cleanly */
	surf.dlightframe = r_framecount;
	surf.dlightbits[0] = 1u;
	cl_dlights[0].origin[0] = 0.0f; cl_dlights[0].origin[1] = 0.0f; cl_dlights[0].origin[2] = 0.0f;
	cl_dlights[0].radius = 255.0f;
	cl_dlights[0].minlight = 0.0f;
	cl_dlights[0].color[0] = 1.0f; cl_dlights[0].color[1] = 0.5f; cl_dlights[0].color[2] = 0.0f;
	cl_dlights[0].dark = false;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 8);
	memcpy (h4, block, 8);
	/* + (255 / 127.5) * (1, 0.5, 0) = +(2, 1, 0) -> (12, 4, 0.5) * 0.5 = (6, 2, 0.25) */
	CHECK (fabsf (LM_HDR_HalfToFloat (h4[0]) - 6.0f) < 0.05f &&
	       fabsf (LM_HDR_HalfToFloat (h4[1]) - 2.0f) < 0.05f,
	       "HDR additive dlight: got (%g %g)", LM_HDR_HalfToFloat (h4[0]), LM_HDR_HalfToFloat (h4[1]));

	cl_dlights[0].dark = true;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 8);
	memcpy (h4, block, 8);
	/* - (2, 1, 0) -> (8, 2, 0.5) * 0.5 = (4, 1, 0.25) */
	CHECK (fabsf (LM_HDR_HalfToFloat (h4[0]) - 4.0f) < 0.05f &&
	       fabsf (LM_HDR_HalfToFloat (h4[1]) - 1.0f) < 0.05f,
	       "HDR dark dlight: got (%g %g)", LM_HDR_HalfToFloat (h4[0]), LM_HDR_HalfToFloat (h4[1]));

	/* 5. gl_coloredlight 0 produces greyscale HDR */
	surf.dlightframe = 0;
	gl_coloredlight.integer = 0;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 8);
	memcpy (h4, block, 8);
	CHECK (h4[0] == h4[1] && h4[1] == h4[2] && LM_HDR_HalfToFloat (h4[0]) > 2.0f,
	       "greyscale HDR got (%g %g %g)",
	       LM_HDR_HalfToFloat (h4[0]), LM_HDR_HalfToFloat (h4[1]), LM_HDR_HalfToFloat (h4[2]));

	/* 6. r_fullbright 1 stores 1.0 even with gl_overbright=1 */
	gl_coloredlight.integer = 1;
	r_fullbright.integer = 1;
	gl_overbright.integer = 1;
	LM_BuildHDRLightMap (&surf, block, BLOCK_WIDTH * 8);
	memcpy (h4, block, 8);
	CHECK (LM_HDR_HalfToFloat (h4[0]) == 1.0f && LM_HDR_HalfToFloat (h4[1]) == 1.0f,
	       "fullbright HDR got %g", LM_HDR_HalfToFloat (h4[0]));

	/* 7. 4-Bpp helpers (LM_BuildDeluxemapBlock & LM_BuildRawLayer) stay 4-Bpp
	 *    even while lightmap_bytes == 8 (RGBA16F), with tight heap allocations
	 *    so any 8-Bpp gutter overrun trips ASan immediately. */
	lightmap_bytes = 8;
	{
		const int dims[2][2] = {{2, 2}, {16, 12}};
		int d;
		for (d = 0; d < 2; d++)
		{
			const int sw = dims[d][0], sh = dims[d][1];
			const int pw = sw + LM_GUTTER * 2, ph = sh + LM_GUTTER * 2;
			const size_t nlux = (size_t)sw * sh;
			byte *samp = (byte *) malloc (nlux * 3);
			byte *dirs = (byte *) malloc (nlux * 3);
			byte *blk4 = (byte *) malloc ((size_t)pw * ph * 4);
			msurface_t ds;
			size_t k;

			memset (&ds, 0, sizeof(ds));
			ds.extents[0] = (sw - 1) * 16;
			ds.extents[1] = (sh - 1) * 16;
			ds.styles[0] = 7;
			ds.styles[1] = 255;
			ds.samples = samp;
			for (k = 0; k < nlux; k++)
			{
				samp[k * 3 + 0] = 100;
				samp[k * 3 + 1] = 120;
				samp[k * 3 + 2] = 140;
				dirs[k * 3 + 0] = 255;	/* +x */
				dirs[k * 3 + 1] = 128;
				dirs[k * 3 + 2] = 128;
			}

			memset (blk4, 0xa5, (size_t)pw * ph * 4);
			LM_BuildDeluxemapBlock (&ds, dirs,
				blk4 + ((size_t)LM_GUTTER * pw + LM_GUTTER) * 4, pw * 4);
			/* Top-left and bottom-right gutter corners must be (255, 128, 128, 255) */
			CHECK (blk4[0] == 255 && blk4[1] == 128 && blk4[2] == 128 && blk4[3] == 255,
			       "deluxe 4-Bpp gutter TL under lightmap_bytes=8: (%u %u %u %u)",
			       blk4[0], blk4[1], blk4[2], blk4[3]);
			k = ((size_t)pw * ph - 1) * 4;
			CHECK (blk4[k] == 255 && blk4[k + 1] == 128 && blk4[k + 2] == 128 && blk4[k + 3] == 255,
			       "deluxe 4-Bpp gutter BR under lightmap_bytes=8: (%u %u %u %u)",
			       blk4[k], blk4[k + 1], blk4[k + 2], blk4[k + 3]);

			memset (blk4, 0xa5, (size_t)pw * ph * 4);
			LM_BuildRawLayer (&ds, 0,
				blk4 + ((size_t)LM_GUTTER * pw + LM_GUTTER) * 4, pw * 4);
			CHECK (blk4[0] == 100 && blk4[1] == 120 && blk4[2] == 140 && blk4[3] == 7,
			       "raw layer 4-Bpp gutter TL under lightmap_bytes=8: (%u %u %u %u)",
			       blk4[0], blk4[1], blk4[2], blk4[3]);
			CHECK (blk4[k] == 100 && blk4[k + 1] == 120 && blk4[k + 2] == 140 && blk4[k + 3] == 7,
			       "raw layer 4-Bpp gutter BR under lightmap_bytes=8: (%u %u %u %u)",
			       blk4[k], blk4[k + 1], blk4[k + 2], blk4[k + 3]);

			free (samp);
			free (dirs);
			free (blk4);
		}
	}

	free (blocklightshdr);
	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
"""


def check_builder(cc, td, texts):
    d = Path(td) / "builder"
    d.mkdir(parents=True, exist_ok=True)
    (d / "lm_hdr.h").write_text(texts[HDR_H])
    rs = texts[GL_RSURF_C]
    parts = [
        block(rs, "static void LM_FillGutterBpp (", GL_RSURF_C),
        block(rs, "static void LM_FillGutter (", GL_RSURF_C),
        block(rs, "static void LM_BuildRawLayer (", GL_RSURF_C),
        block(rs, "static void LM_BuildDeluxemapBlock (", GL_RSURF_C),
        block(rs, "static void LM_AddDynamicLightsHDR (", GL_RSURF_C),
        block(rs, "static void LM_BuildHDRLightMap (", GL_RSURF_C),
    ]
    (d / "drv.c").write_text(BUILDER_SHIM + "\n".join(parts) + BUILDER_DRIVER)
    exe = d / "drv"
    run([cc, "-std=gnu11", "-O1", "-g", "-w"] + SAN +
        ["-I", str(d), "-o", str(exe), str(d / "drv.c"), "-lm"],
        "does not build: LM_BuildHDRLightMap")
    out = run([str(exe)], "LM_BuildHDRLightMap", ASAN_ENV)
    expect("ok" in out, "LM_BuildHDRLightMap:\n" + out)


def check_pins(texts):
    # qmodel_t layout: lightdata_hdr after partial_skins, before light_profile/lightgrid/cache
    gmh = texts[GL_MOD_H]
    expect(re.search(r"unsigned int\s+partial_skins;[^\n]*\n\s*"
                     r"unsigned int\s+\*lightdata_hdr;[^\n]*\n\s*"
                     r"const struct model_light_s \*light_profile;", gmh),
           "gl_model.h: lightdata_hdr must sit in the qmodel_t tail after partial_skins")
    expect("unsigned int\t*samples_hdr;" in gmh, "gl_model.h: msurface_t missing samples_hdr")

    # cl_brush.h wires Mod_LoadHDRLighting and s->samples_hdr
    cbh = texts[CL_BRUSH_H]
    expect("Mod_LoadHDRLighting (l);" in cbh, "cl_brush.h: missing Mod_LoadHDRLighting (l)")
    expect("s->samples_hdr = (loadmodel->lightdata_hdr && s->samples && loadmodel->lightdata)" in cbh,
           "cl_brush.h: missing s->samples_hdr wiring")

    # r_lightmap_format archived cvar + callback
    expect("extern\tcvar_t\tr_lightmap_format;" in texts[GLQUAKE_H], "glquake.h: missing r_lightmap_format extern")
    rmisc = texts[GL_RMISC_C]
    expect("Cvar_RegisterVariable (&r_lightmap_format);" in rmisc and
           "Cvar_SetCallback (&r_lightmap_format, R_LightmapFormatChanged);" in rmisc,
           "gl_rmisc.c: r_lightmap_format must be registered with R_LightmapFormatChanged callback")

    # gl_rsurf.c uploads & fallbacks
    rs = texts[GL_RSURF_C]
    expect('cvar_t\t\tr_lightmap_format = {"r_lightmap_format", "", CVAR_ARCHIVE};' in rs,
           "gl_rsurf.c: r_lightmap_format must default to \"\" with CVAR_ARCHIVE")
    bl = block(rs, "void GL_BuildLightmaps (", GL_RSURF_C)
    expect("LM_SelectFormat ();" in bl,
           "gl_rsurf.c: GL_BuildLightmaps must call LM_SelectFormat ()")
    zero_pages = "memset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);"
    expect("LM_ApplyFormat (LM_HDR_FMT_RGBA8);\n\t\t" + zero_pages in bl,
           "gl_rsurf.c: GL_BuildLightmaps HDR fallback must zero lightmaps[] before rebuilding RGBA8")
    rfc = block(rs, "void R_LightmapFormatChanged (", GL_RSURF_C)
    expect(rfc.count(zero_pages) == 2,
           "gl_rsurf.c: R_LightmapFormatChanged must zero lightmaps[] on format switch AND driver-rejection revert")
    expect("lightmap_upload_format, lightmap_upload_type" in block(rs, "static qboolean LM_StitchAtlas (", GL_RSURF_C),
           "gl_rsurf.c: LM_StitchAtlas must upload with lightmap_upload_format/type")
    expect("R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_texture, 0, GL_RGBA8," in
           block(rs, "static void LM_BuildDeluxemap (", GL_RSURF_C),
           "gl_rsurf.c: LM_BuildDeluxemap must upload GL_RGBA8, not lightmap_internalformat")
    expect("R_TexImage2D (GL_TEXTURE_2D, lm_style_layers[k], 0, GL_RGBA8," in
           block(rs, "static qboolean LM_BuildStyleLayers (", GL_RSURF_C),
           "gl_rsurf.c: LM_BuildStyleLayers must upload GL_RGBA8")
    expect("!GL_LM_IsHDR ()" in block(rs, "void R_LightStyles_FrameSetup (", GL_RSURF_C),
           "gl_rsurf.c: R_LightStyles_FrameSetup must disable GPU lightstyles on HDR lightmaps")
    expect("need_page_bytes > lightmap_page_bytes" in block(rs, "static qboolean LM_EnsurePages (", GL_RSURF_C),
           "gl_rsurf.c: LM_EnsurePages must grow backing store when lightmap_bytes increases to 8")

    # world_dlight.inc preserves HDR headroom > 1.0 under clustered dlights
    wd = texts[WDLIGHT_INC]
    expect("float in_peak = max(1.0, max(lm.r, max(lm.g, lm.b)));" in wd and
           "if (in_peak > 1.0) return lm;" in wd,
           "world_dlight.inc: ClusteredDlightMat must preserve HDR lightmap headroom > 1.0")

    # extended.yml runs this test
    expect("python3 tools/test_hdr_lightmaps.py" in texts[EXTENDED],
           "extended.yml must run tools/test_hdr_lightmaps.py")


def run_all(cc, td, texts, base=None):
    check_pins(texts)
    if base is None or texts[HDR_H] != base[HDR_H] or texts[TEST_C] != base[TEST_C]:
        check_unit(cc, td, texts)
    if base is None or texts[HDR_H] != base[HDR_H] or texts[GL_MOD_C] != base[GL_MOD_C]:
        check_loader(cc, td, texts)
    if base is None or texts[HDR_H] != base[HDR_H] or texts[GL_RLIGHT_C] != base[GL_RLIGHT_C]:
        check_rlight(cc, td, texts)
    if base is None or texts[HDR_H] != base[HDR_H] or texts[GL_RSURF_C] != base[GL_RSURF_C]:
        check_builder(cc, td, texts)


MUTANTS = [
    (HDR_H, "resolve: AUTO upgrades LDR map to HDR", "if (!has_hdr_data)\n\t\treturn LM_HDR_FMT_RGBA8;",
     "if (has_hdr_data < 0)\n\t\treturn LM_HDR_FMT_RGBA8;"),
    (HDR_H, "resolve: SDL_GPU keeps unsupported RGB9_E5",
     "return is_sdlgpu ? LM_HDR_FMT_RGBA16F : LM_HDR_FMT_RGB9_E5;\n}",
     "return is_sdlgpu ? LM_HDR_FMT_RGB9_E5 : LM_HDR_FMT_RGB9_E5;\n}"),
    (HDR_H, "pack e5bgr9: drops exponent carry", "if (maxm >= 512)", "if (maxm < 0)"),
    (HDR_H, "pack e5bgr9: clamps HDR to 1.0",
     "else if (r > LM_HDR_E5BGR9_MAX) r = LM_HDR_E5BGR9_MAX;",
     "else if (r > 1.0f) r = 1.0f;"),
    (HDR_H, "unpack e5bgr9: wrong blue shift", "(word >> 18) & 0x1FFu", "(word >> 17) & 0x1FFu"),
    (HDR_H, "half: skips subnormals", "if (exp < -14)", "if (exp < -100)"),
    (HDR_H, "bounds: accepts INT_MAX samples", "samples <= (long)((INT_MAX - 64) / 4)", "samples > 0"),
    (GL_MOD_C, "loader: skips sample count match", "if (n != mod_lightsamples)", "if (0)"),
    (GL_MOD_C, "loader: replaces mono when gl_coloredlight 0",
     "if (!gl_coloredlight.integer && l->filelen > 0)", "if (0)"),
    (CL_BRUSH_H, "brush: omits Mod_LoadHDRLighting", "Mod_LoadHDRLighting (l);", "/* dropped */"),
    (GL_RLIGHT_C, "rlight: ignores samples_hdr", "if (surf->samples_hdr)", "if (0)"),
    (GL_RSURF_C, "builder: skips overbright 0.5 pre-scale",
     "const float\tout_scale = (gl_overbright.integer && !r_fullbright.integer) ? 0.5f : 1.0f;",
     "const float\tout_scale = 1.0f;"),
    (GL_RSURF_C, "builder: drops RGBA16F alpha 1.0", "LM_HDR_PackRGBA16F (half4, r, g, b, 1.0f);",
     "LM_HDR_PackRGBA16F (half4, r, g, b, 0.0f);"),
    (GL_RSURF_C, "deluxe: uses HDR internalformat",
     "R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_texture, 0, GL_RGBA8,",
     "R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_texture, 0, lightmap_internalformat,"),
    (GL_RSURF_C, "deluxe: gutter uses 8-Bpp lightmap_bytes",
     "\t\t\tdest[3] = 255;\n\t\t}\n\t}\n\tLM_FillGutterBpp (block, stride, smax, tmax, 4);",
     "\t\t\tdest[3] = 255;\n\t\t}\n\t}\n\tLM_FillGutter (block, stride, smax, tmax);"),
    (GL_RSURF_C, "raw layer: gutter uses 8-Bpp lightmap_bytes",
     "\t\t\tdest[3] = surf->styles[map];\n\t\t}\n\t}\n\tLM_FillGutterBpp (block, stride, smax, tmax, 4);",
     "\t\t\tdest[3] = surf->styles[map];\n\t\t}\n\t}\n\tLM_FillGutter (block, stride, smax, tmax);"),
    (GL_RSURF_C, "fallback: GL_BuildLightmaps skips lightmaps zero",
     "\t\tLM_ApplyFormat (LM_HDR_FMT_RGBA8);\n\t\tmemset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);",
     "\t\tLM_ApplyFormat (LM_HDR_FMT_RGBA8);"),
    (GL_RSURF_C, "fallback: R_LightmapFormatChanged skips revert lightmaps zero",
     "\t\t\tLM_ApplyFormat (old_fmt);\n\t\t\tmemset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);",
     "\t\t\tLM_ApplyFormat (old_fmt);"),
    (WDLIGHT_INC, "shader: crushes HDR lightmaps under dlights",
     "if (in_peak > 1.0) return lm;", "/* crushed */"),
]


def main():
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cc, td, base)
        except Fail as f:
            sys.exit("FAIL: HDR lightmaps (#1304 L5):\n" + str(f))
        caught = 0
        for rel, name, old, new in MUTANTS:
            count = base[rel].count(old)
            if count != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, count, rel))
            mt = dict(base)
            mt[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, os.path.join(td, "m%d" % caught), mt, base)
            except Fail as f:
                if str(f).startswith("does not build"):
                    sys.exit("FAIL: mutant %r failed to compile:\n%s" % (name, f))
                caught += 1
                continue
            sys.exit("FAIL: mutant %r survived" % name)
    print("PASS HDR lightmaps (#1304 L5): LIGHTING_E5BGR9 loader, RGB9_E5/RGBA16F packing & bounds "
          "(ASan/UBSan + 2000 fuzz), gl_rlight HDR sampling, gl_rsurf HDR builder & gutter, "
          "and world_dlight HDR headroom; %d mutants caught" % caught)


if __name__ == "__main__":
    main()
