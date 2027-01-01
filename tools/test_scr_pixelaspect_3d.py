#!/usr/bin/env python3
"""scr_pixelaspect (2D Aspect) must not alter the 3D viewport (#3629).

VID_RecalcInterfaceSize squashes vid.width / vid.height from vid.conwidth /
vid.conheight so CANVAS_DEFAULT and the 2D HUD pick up scr_pixelaspect.
r_refdef.vrect lives in vid.width x vid.height space, so any 3D calculation
that takes r_refdef.vrect.width / r_refdef.vrect.height directly instead of
mapping to actual pixel dimensions inherits the 2D squash:

  * SCR_CalcRefdef (engine/h2shared/gl_screen.c) passed squashed vrect dims
    to AdaptFovx / CalcFovy, distorting the 3D world projection and FOV.
  * R_ViewModelBegin (engine/hexen2/gl_rmain.c) computed the viewmodel
    projection aspect from squashed vrect dims when r_viewmodel_fov > 0.
  * MZ_GunPoint (engine/hexen2/cl_muzzle.c) mirrored that squashed aspect.
  * PP_DiamondBloom (engine/h2shared/gl_postprocess.c) sized the bloom FBO
    from squashed v->width / v->height instead of native viewport pixels.

This extracts the real functions from those files, compiles them under
ASan/UBSan, verifies 3D invariance across scr_pixelaspect values (while
vid_pixelaspect still governs 3D pixel aspect), and verifies four mutants
revert each fix and fail at runtime.

  python3 tools/test_scr_pixelaspect_3d.py
  python3 tools/test_scr_pixelaspect_3d.py --no-mutants
"""
from pathlib import Path
import argparse
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

FILES = {
    "glquake": "engine/h2shared/glquake.h",
    "screen": "engine/h2shared/gl_screen.c",
    "rmain": "engine/hexen2/gl_rmain.c",
    "muzzle": "engine/hexen2/cl_muzzle.c",
    "post": "engine/h2shared/gl_postprocess.c",
}


def extract_function(src: str, signature_re: str) -> str:
    """Extract a C function definition starting at signature_re using brace balance."""
    m = re.search(signature_re, src, re.MULTILINE)
    if not m:
        raise RuntimeError(f"function not found: {signature_re}")
    start = m.start()
    brace = src.find("{", m.end() - 1)
    if brace < 0:
        raise RuntimeError(f"opening brace not found: {signature_re}")
    depth = 0
    i = brace
    n = len(src)
    in_str = False
    in_chr = False
    in_line_comment = False
    in_block_comment = False
    while i < n:
        c = src[i]
        nxt = src[i + 1] if i + 1 < n else ""
        if in_line_comment:
            if c == "\n":
                in_line_comment = False
        elif in_block_comment:
            if c == "*" and nxt == "/":
                in_block_comment = False
                i += 1
        elif in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        elif in_chr:
            if c == "\\":
                i += 1
            elif c == "'":
                in_chr = False
        else:
            if c == "/" and nxt == "/":
                in_line_comment = True
                i += 1
            elif c == "/" and nxt == "*":
                in_block_comment = True
                i += 1
            elif c == '"':
                in_str = True
            elif c == "'":
                in_chr = True
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    return src[start : i + 1]
        i += 1
    raise RuntimeError(f"unterminated function: {signature_re}")


PRELUDE = r'''
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GLQUAKE 1
#define true 1
#define false 0
#define PITCH 0
#define YAW 1
#define ROLL 2
#define GL_MAT_PROJECTION 1
#define GL_MAT_MODELVIEW 2
#define GL_FRAMEBUFFER 1
#define GL_TRIANGLES 1
#define GL_ONE 1
#define GL_SRC_ALPHA 2
#define GL_ONE_MINUS_SRC_ALPHA 3
#define UI_SBAR_CANVAS_HEIGHT 200
#define mod_alias 1

typedef int qboolean;
typedef double GLdouble;
typedef unsigned int GLuint;
typedef int GLint;
typedef float vec_t;
typedef vec_t vec3_t[3];

typedef struct vrect_s {
	int x, y, width, height;
	struct vrect_s *pnext;
} vrect_t;

typedef struct {
	int width, height;
	int conwidth, conheight;
	int recalc_refdef;
	float guipixelaspect;
} viddef_t;

typedef struct {
	const char *name;
	const char *string;
	int integer;
	float value;
} cvar_t;

typedef struct {
	vrect_t vrect;
	vec3_t vieworg;
	vec3_t viewangles;
	float fov_x, fov_y;
} refdef_t;

typedef struct {
	int type;
} qmodel_t;

typedef struct {
	qmodel_t *model;
	vec3_t origin;
	vec3_t angles;
} entity_t;

typedef struct {
	int intermission;
	entity_t viewent;
} client_state_t;

typedef struct {
	vec3_t scale;
} newmdl_t;

static viddef_t vid;
static refdef_t r_refdef;
static vrect_t scr_vrect;
static client_state_t cl;
static int glwidth, glheight;
static int sb_lines;
static int scr_fullupdate;
static qboolean csqc_active;
static float stub_vid_pixelaspect = 1.0f;

static cvar_t scr_viewsize = {"viewsize", "110", 110, 110.0f};
static cvar_t scr_fov = {"fov", "90", 90, 90.0f};
static cvar_t scr_zoomfov = {"zoom_fov", "40", 40, 40.0f};
static cvar_t scr_fov_adapt = {"scr_fov_adapt", "1", 1, 1.0f};
static cvar_t scr_fov_effective = {"fov_effective", "0", 0, 0.0f};
static cvar_t scr_fov_effective_y = {"fov_effective_y", "0", 0, 0.0f};
static cvar_t r_viewmodel_fov = {"r_viewmodel_fov", "70", 70, 70.0f};

static cvar_t gl_bloom = {"gl_bloom", "1", 1, 1.0f};
static cvar_t gl_bloom_diamond_size = {"gl_bloom_diamond_size", "8", 8, 8.0f};
static cvar_t gl_bloom_alpha = {"gl_bloom_alpha", "0.5", 0, 0.5f};
static cvar_t gl_bloom_sample_size = {"gl_bloom_sample_size", "256", 256, 256.0f};
static cvar_t gl_bloom_fast_sample = {"gl_bloom_fast_sample", "0", 0, 0.0f};
static cvar_t gl_bloom_darken = {"gl_bloom_darken", "4", 4, 4.0f};
static cvar_t gl_bloom_intensity = {"gl_bloom_intensity", "1", 1, 1.0f};

static int pp_native_w, pp_native_h;
static GLuint pp_native_fbo = 1, pp_native_color_tex = 2;
static GLuint bloom_bright_prog = 3, bloom_down_prog = 4, bloom_up_prog = 5;
static GLuint bloom_dummy_vao = 6;
static GLint bloom_bright_loc_scene = 1, bloom_down_loc_scene = 1, bloom_up_loc_scene = 1;
static GLuint bloom_fbo[2] = {10, 11}, bloom_tex[2] = {12, 13};
static int bloom_w[2], bloom_h[2];
static struct { float view[4]; } bloom_params;

static double rec_frustum_xmax, rec_frustum_ymax;
static int rec_frustum_calls;
static int rec_bloom_alloc_w, rec_bloom_alloc_h;

static void Sys_Error (const char *fmt, ...) {
	va_list ap;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	fputc ('\n', stderr);
	exit (2);
}

static void Cvar_SetQuick (cvar_t *var, const char *value) {
	var->string = value;
	var->value = (float)atof (value);
	var->integer = atoi (value);
}

static void Cvar_SetValueROM (const char *name, float value) {
	if (!strcmp (name, "fov_effective"))
		scr_fov_effective.value = value;
	else if (!strcmp (name, "fov_effective_y"))
		scr_fov_effective_y.value = value;
}

static void SCR_ClampFov (cvar_t *var, float max) {
	if (var->value < 10.0f) var->value = 10.0f;
	if (var->value > max) var->value = max;
}

static void SB_ViewSizeChanged (void) {}
static void Sbar_Changed (void) {}
static qboolean SbarQ_Active (void) { return false; }
static int SbarQ_Lines (void) { return 0; }
static void SCR_SbarCanvasSize (int *w, int *h) { *w = 320; *h = 200; }
static float SCR_ZoomedFov (void) { return scr_fov.value; }
static float VID_PixelAspect (void) { return stub_vid_pixelaspect; }

static void R_GunDepthRange (void) {}
static void GL_MatrixMode (int m) { (void)m; }
static void GL_PushMatrix (void) {}
static void GL_LoadIdentity (void) {}
static void GL_Frustum (double l, double r, double b, double t, double n, double f) {
	(void)l; (void)b; (void)n; (void)f;
	rec_frustum_xmax = r;
	rec_frustum_ymax = t;
	rec_frustum_calls++;
}

static void VectorCopy (const vec3_t in, vec3_t out) {
	out[0] = in[0]; out[1] = in[1]; out[2] = in[2];
}
static float V_GunFovScale (void) { return 1.0f; }
static const newmdl_t *MZ_GunHeader (const qmodel_t *m) {
	static const newmdl_t hdr = {{1.0f, 1.0f, 1.0f}};
	(void)m;
	return &hdr;
}
static void V_GunOffset (const vec3_t scale, float fovscale, vec3_t out) {
	(void)scale; (void)fovscale;
	out[0] = out[1] = out[2] = 0.0f;
}

static void PP_DeleteBloomFBOs (void) {}
static qboolean PP_AllocateBloomTargets (int n, qboolean mip) {
	(void)n; (void)mip;
	rec_bloom_alloc_w = bloom_w[0];
	rec_bloom_alloc_h = bloom_h[0];
	return true;
}
static void R_BindFramebuffer (int target, GLuint fb) { (void)target; (void)fb; }
static void R_SetDepthTest (qboolean b) { (void)b; }
static void R_SetCull (qboolean b) { (void)b; }
static void R_SetBlend (qboolean b) { (void)b; }
static void R_SetBlendFunc (int s, int d) { (void)s; (void)d; }
static void R_BindVertexArray (GLuint vao) { (void)vao; }
static void R_SetViewport (int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
static void R_UseProgram (GLuint p) { (void)p; }
static void R_BindTextureSlot (int s, GLuint t) { (void)s; (void)t; }
static void R_ProgramSamplerUnit (GLuint p, GLint loc, const char *n, int u) {
	(void)p; (void)loc; (void)n; (void)u;
}
static void PP_PushBloomParams (float a, float b, float c, float d) {
	(void)a; (void)b; (void)c; (void)d;
}
static void R_DrawArrays (int m, int f, int c) { (void)m; (void)f; (void)c; }

#include "gl_display_math.h"
#include "cl_muzzle_math.h"
'''

DRIVER = r'''
static void set_mode (int fb_w, int fb_h, int con_w, float scr_pa)
{
	int con_h = (int)((long long)con_w * fb_h / fb_w);
	float clamped = scr_pa < 0.5f ? 0.5f : (scr_pa > 2.0f ? 2.0f : scr_pa);
	glwidth = pp_native_w = fb_w;
	glheight = pp_native_h = fb_h;
	vid.conwidth = con_w;
	vid.conheight = con_h;
	vid.guipixelaspect = clamped;
	vid.width = (int)((float)con_w / (clamped > 1.0f ? clamped : 1.0f));
	vid.height = (int)((float)con_h * (clamped < 1.0f ? clamped : 1.0f));
	if (vid.width < 1) vid.width = 1;
	if (vid.height < 1) vid.height = 1;
}

static int near_f (double a, double b, double tol)
{
	return fabs (a - b) <= tol;
}

int main (void)
{
	static const struct { int w, h, con_w; } modes[] = {
		{ 1920, 1080, 640 },
		{ 1366,  768, 640 },
		{ 1280,  800, 640 },
		{  800,  600, 640 },
		{  320,  200, 320 },
	};
	static const float aspects[] = { 1.0f, 5.0f / 6.0f, 2.0f, 0.5f, 4.0f / 3.0f };
	qmodel_t gun_model = { mod_alias };
	size_t m, a;

	/* 1. Default viewsize (110): 3D FOV, viewmodel projection, muzzle world point,
	 * and diamond bloom dimensions must be invariant under scr_pixelaspect. */
	for (m = 0; m < sizeof(modes) / sizeof(modes[0]); m++)
	{
		float ref_fov_x = 0, ref_fov_y = 0;
		double ref_vm_x = 0, ref_vm_y = 0;
		vec3_t ref_tip = {0, 0, 0};
		int ref_bw = 0, ref_bh = 0;

		scr_viewsize.integer = 110;
		scr_viewsize.value = 110.0f;
		scr_fov.value = 90.0f;
		scr_fov_adapt.integer = 1;
		r_viewmodel_fov.value = 70.0f;
		stub_vid_pixelaspect = 1.0f;

		cl.viewent.model = &gun_model;
		cl.viewent.origin[0] = 0; cl.viewent.origin[1] = 0; cl.viewent.origin[2] = 0;
		cl.viewent.angles[0] = 0; cl.viewent.angles[1] = 0; cl.viewent.angles[2] = 0;
		r_refdef.vieworg[0] = 0; r_refdef.vieworg[1] = 0; r_refdef.vieworg[2] = 0;
		r_refdef.viewangles[0] = 0; r_refdef.viewangles[1] = 0; r_refdef.viewangles[2] = 0;

		for (a = 0; a < sizeof(aspects) / sizeof(aspects[0]); a++)
		{
			vec3_t tip_local = { 24.0f, 6.0f, -4.0f };
			vec3_t tip_world = { 0, 0, 0 };

			set_mode (modes[m].w, modes[m].h, modes[m].con_w, aspects[a]);
			SCR_CalcRefdef ();

			rec_frustum_calls = 0;
			R_ViewModelBegin (false);
			if (rec_frustum_calls != 1)
			{
				fprintf (stderr, "FAIL: R_ViewModelBegin did not call GL_Frustum\n");
				return 1;
			}

			if (!MZ_GunPoint (tip_local, tip_world))
			{
				fprintf (stderr, "FAIL: MZ_GunPoint returned false\n");
				return 1;
			}

			bloom_w[0] = bloom_h[0] = 0;
			rec_bloom_alloc_w = rec_bloom_alloc_h = 0;
			PP_DiamondBloom ();

			if (a == 0)
			{
				ref_fov_x = r_refdef.fov_x;
				ref_fov_y = r_refdef.fov_y;
				ref_vm_x = rec_frustum_xmax;
				ref_vm_y = rec_frustum_ymax;
				VectorCopy (tip_world, ref_tip);
				ref_bw = rec_bloom_alloc_w;
				ref_bh = rec_bloom_alloc_h;
			}
			else
			{
				if (!near_f (r_refdef.fov_x, ref_fov_x, 1e-4) ||
				    !near_f (r_refdef.fov_y, ref_fov_y, 1e-4) ||
				    !near_f (scr_fov_effective.value, ref_fov_x, 1e-4) ||
				    !near_f (scr_fov_effective_y.value, ref_fov_y, 1e-4))
				{
					fprintf (stderr,
						"FAIL: mode %dx%d aspect %.4f changed 3D FOV: (%.4f,%.4f) vs (%.4f,%.4f)\n",
						modes[m].w, modes[m].h, aspects[a],
						r_refdef.fov_x, r_refdef.fov_y, ref_fov_x, ref_fov_y);
					return 1;
				}
				if (!near_f (rec_frustum_xmax, ref_vm_x, 1e-6) ||
				    !near_f (rec_frustum_ymax, ref_vm_y, 1e-6))
				{
					fprintf (stderr,
						"FAIL: mode %dx%d aspect %.4f changed viewmodel frustum: (%.6f,%.6f) vs (%.6f,%.6f)\n",
						modes[m].w, modes[m].h, aspects[a],
						rec_frustum_xmax, rec_frustum_ymax, ref_vm_x, ref_vm_y);
					return 1;
				}
				if (!near_f (tip_world[0], ref_tip[0], 1e-4) ||
				    !near_f (tip_world[1], ref_tip[1], 1e-4) ||
				    !near_f (tip_world[2], ref_tip[2], 1e-4))
				{
					fprintf (stderr,
						"FAIL: mode %dx%d aspect %.4f changed muzzle tip: (%.4f,%.4f,%.4f) vs (%.4f,%.4f,%.4f)\n",
						modes[m].w, modes[m].h, aspects[a],
						tip_world[0], tip_world[1], tip_world[2],
						ref_tip[0], ref_tip[1], ref_tip[2]);
					return 1;
				}
				if (rec_bloom_alloc_w != ref_bw || rec_bloom_alloc_h != ref_bh)
				{
					fprintf (stderr,
						"FAIL: mode %dx%d aspect %.4f changed diamond bloom size: %dx%d vs %dx%d\n",
						modes[m].w, modes[m].h, aspects[a],
						rec_bloom_alloc_w, rec_bloom_alloc_h, ref_bw, ref_bh);
					return 1;
				}
			}
		}
	}

	/* 2. Inset viewsize (80) on 1920x1080: 3D FOV stays invariant under 5:6 and 2. */
	{
		float ref_x, ref_y;
		scr_viewsize.integer = 80;
		scr_viewsize.value = 80.0f;
		set_mode (1920, 1080, 640, 1.0f);
		SCR_CalcRefdef ();
		ref_x = r_refdef.fov_x;
		ref_y = r_refdef.fov_y;

		set_mode (1920, 1080, 640, 5.0f / 6.0f);
		SCR_CalcRefdef ();
		if (!near_f (r_refdef.fov_x, ref_x, 1e-4) || !near_f (r_refdef.fov_y, ref_y, 1e-4))
		{
			fprintf (stderr, "FAIL: viewsize 80 FOV drifted at 5:6: (%.4f,%.4f) vs (%.4f,%.4f)\n",
				 r_refdef.fov_x, r_refdef.fov_y, ref_x, ref_y);
			return 1;
		}
	}

	/* 3. Viewsize 100 with status bar reservation: tan(fov_x/2)/tan(fov_y/2) must
	 * match the actual rendered pixel viewport aspect, never the squashed vid space. */
	{
		double proj_aspect, vp_aspect;
		scr_viewsize.integer = 100;
		scr_viewsize.value = 100.0f;
		set_mode (1920, 1080, 640, 5.0f / 6.0f);
		SCR_CalcRefdef ();
		proj_aspect = tan (r_refdef.fov_x * M_PI / 360.0) / tan (r_refdef.fov_y * M_PI / 360.0);
		vp_aspect = ((double)r_refdef.vrect.width * glwidth / vid.width) /
			    ((double)r_refdef.vrect.height * glheight / vid.height);
		if (!near_f (proj_aspect, vp_aspect, 1e-4))
		{
			fprintf (stderr, "FAIL: viewsize 100 projection aspect %.4f != viewport aspect %.4f\n",
				 proj_aspect, vp_aspect);
			return 1;
		}
	}

	/* 4. 3D vid_pixelaspect (VID_PixelAspect) still governs 3D FOV, independent of
	 * scr_pixelaspect: 320x200 displayed at 4:3 (par 5:6) must match 4:3 Hor+ FOV (90). */
	{
		scr_viewsize.integer = 110;
		scr_viewsize.value = 110.0f;
		stub_vid_pixelaspect = 5.0f / 6.0f;
		set_mode (320, 200, 320, 1.0f);
		SCR_CalcRefdef ();
		if (!near_f (r_refdef.fov_x, 90.0, 1e-3))
		{
			fprintf (stderr, "FAIL: vid_pixelaspect 5:6 on 320x200 gave fov_x %.4f, want 90\n",
				 r_refdef.fov_x);
			return 1;
		}
		set_mode (320, 200, 320, 5.0f / 6.0f);
		SCR_CalcRefdef ();
		if (!near_f (r_refdef.fov_x, 90.0, 1e-3))
		{
			fprintf (stderr, "FAIL: scr_pixelaspect 5:6 disturbed vid_pixelaspect 5:6 (fov_x %.4f)\n",
				 r_refdef.fov_x);
			return 1;
		}
	}

	return 0;
}
'''


def build_and_run(sources: dict[str, str], work: Path, label: str) -> tuple[bool, bool, str]:
    """Return (compiled_ok, passed, output)."""
    fn_view = extract_function(sources["glquake"], r"static inline void GL_ViewRectToPixels\s*\(")
    fn_adapt = extract_function(sources["screen"], r"static float AdaptFovx\s*\(")
    fn_fovy = extract_function(sources["screen"], r"static float CalcFovy\s*\(")
    fn_pub = extract_function(sources["screen"], r"static void SCR_PublishEffectiveFov\s*\(")
    fn_refdef = extract_function(sources["screen"], r"static void SCR_CalcRefdef\s*\(")
    fn_vm = extract_function(sources["rmain"], r"static void R_ViewModelBegin\s*\(")
    fn_mz = extract_function(sources["muzzle"], r"static qboolean MZ_GunPoint\s*\(")
    fn_bloom = extract_function(sources["post"], r"static void PP_DiamondBloom\s*\(")

    c_src = "\n\n".join([
        PRELUDE,
        fn_view,
        fn_adapt,
        fn_fovy,
        fn_pub,
        fn_refdef,
        fn_vm,
        fn_mz,
        fn_bloom,
        DRIVER,
    ])
    c_path = work / f"{label}.c"
    exe = work / label
    c_path.write_text(c_src)

    cc = os.environ.get("CC", "cc")
    comp = subprocess.run(
        [
            cc,
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            "-fsanitize=address,undefined",
            "-I",
            str(ROOT / "engine/h2shared"),
            "-I",
            str(ROOT / "engine/hexen2"),
            str(c_path),
            "-lm",
            "-o",
            str(exe),
        ],
        capture_output=True,
        text=True,
    )
    if comp.returncode != 0:
        return False, False, comp.stderr

    run = subprocess.run([str(exe)], capture_output=True, text=True)
    return True, run.returncode == 0, run.stdout + run.stderr


MUTANTS = [
    (
        "screen_squashed_fov",
        "screen",
        "GL_ViewRectToPixels (&r_refdef.vrect, glwidth, glheight, &view_w, &view_h);",
        "view_w = (float)r_refdef.vrect.width; view_h = (float)r_refdef.vrect.height;",
        False,
    ),
    (
        "viewmodel_squashed_aspect",
        "rmain",
        "GL_ViewRectToPixels (&r_refdef.vrect, glwidth, glheight, &view_w, &view_h);",
        "view_w = (float)r_refdef.vrect.width; view_h = (float)r_refdef.vrect.height;",
        False,
    ),
    (
        "muzzle_squashed_aspect",
        "muzzle",
        "GL_ViewRectToPixels (&r_refdef.vrect, glwidth, glheight, &view_w, &view_h);",
        "view_w = (float)r_refdef.vrect.width; view_h = (float)r_refdef.vrect.height;",
        False,
    ),
    (
        "bloom_squashed_size",
        "post",
        "GL_ViewRectToPixels (v, pp_native_w, pp_native_h, &view_w, &view_h);",
        "view_w = (float)v->width; view_h = (float)v->height;",
        False,
    ),
    (
        "control_noop",
        "screen",
        "SCR_PublishEffectiveFov ();",
        "SCR_PublishEffectiveFov (); /* control */",
        True,
    ),
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-mutants", action="store_true")
    args = ap.parse_args()

    sources = {k: (ROOT / rel).read_text() for k, rel in FILES.items()}

    with tempfile.TemporaryDirectory() as td:
        work = Path(td)
        compiled, passed, out = build_and_run(sources, work, "real")
        if not compiled:
            print(f"FAIL: harness failed to compile:\n{out}", file=sys.stderr)
            return 1
        if not passed:
            print(f"FAIL: real sources failed:\n{out}", file=sys.stderr)
            return 1

        if not args.no_mutants:
            for name, key, old, new, expect_pass in MUTANTS:
                if old not in sources[key]:
                    print(f"FAIL: mutant {name} target not found in {FILES[key]}", file=sys.stderr)
                    return 1
                mut = dict(sources)
                mut[key] = sources[key].replace(old, new, 1)
                c_ok, r_ok, mout = build_and_run(mut, work, f"mut_{name}")
                if not c_ok:
                    print(f"FAIL: mutant {name} failed to compile:\n{mout}", file=sys.stderr)
                    return 1
                if r_ok != expect_pass:
                    want = "pass" if expect_pass else "fail"
                    print(f"FAIL: mutant {name} did not {want}:\n{mout}", file=sys.stderr)
                    return 1

    mode = "real sources" if args.no_mutants else "real sources + 4 mutants + control"
    print(f"PASS: scr_pixelaspect does not alter 3D FOV, viewmodel, muzzle or bloom ({mode})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
