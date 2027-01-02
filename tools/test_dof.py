#!/usr/bin/env python3
"""Depth of field, r_dof (GitHub #181).

The arithmetic is engine/h2shared/gl_dof_math.h, plain C.  This compiles it
on its own and checks it:

  * depth linearisation: for the projection GL_Frustum (gl_matrix.c) builds,
    forward-Z and reversed-Z, the full depth range and both halves of the
    mirror pass's split, DOF_LinearDepth inverts the depth the matrix writes
    (computed here independently, clip -> NDC -> window); a depth outside
    the view's slice reads as beyond the far plane, never as near;
  * the viewmodel cutoff is the distance R_ViewModelBegin's 30% slice ends
    at, between the near plane and anything the player can walk up to;
  * the circle of confusion is zero at the focus, never decreases away from
    it on either side, reaches exactly 1 at r_dof_range and stays there,
    is zero for the viewmodel, and survives a zero or negative range;
  * the blur radius, the auto-focus ease and the manual focus clamp.

Then it pins the C to the rest of the engine: the shader's copy of the
arithmetic (engine/shaders/sdof_frag.glsl), the constants it shares with
gl_rmain.c (NEARCLIP, the far-plane clamp, the viewmodel slice), and the
r_dof 0 contract in gl_postprocess.c: the cvar is the first thing tested,
before any target is made or any pass drawn, so a frame at r_dof 0 is the
frame it was before.  Planted bugs must fail; `--no-mutants` skips them.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MATH = "engine/h2shared/gl_dof_math.h"
PP = "engine/h2shared/gl_postprocess.c"
SHADER = "engine/shaders/sdof_frag.glsl"
TABLE = "engine/h2shared/gl_shader.c"
RMAIN = "engine/hexen2/gl_rmain.c"
MATRIX = "engine/h2shared/gl_matrix.c"
FILES = (MATH, PP, SHADER, TABLE, RMAIN, MATRIX)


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
#include <math.h>
#include "gl_dof_math.h"

static int	failures;

#define CHECK(cond, ...) do { if (!(cond)) { printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

/* The window-space depth GL_Frustum's matrix gives a point z units in
 * front of the eye, worked out the long way: clip, divide, depth range. */
static double window_depth (double n, double f, int reversed, double dmin, double dmax, double z)
{
	double p22, p23, zc, wc, ndc, d01;

	if (reversed) { p22 = n / (f - n); p23 = f * n / (f - n); }
	else { p22 = -(f + n) / (f - n); p23 = -2.0 * f * n / (f - n); }
	zc = p22 * -z + p23;	/* eye-space z is -z */
	wc = z;
	ndc = zc / wc;
	d01 = reversed ? ndc : 0.5 * ndc + 0.5;
	return dmin + d01 * (dmax - dmin);
}

int main (void)
{
	static const double zs[] = { 4.5, 8, 16, 64, 256, 1000, 4000, 12000, 16000, 60000, 200000 };
	static const float ranges[][2] = { { 0.0f, 1.0f }, { 0.0f, 0.5f }, { 0.5f, 1.0f } };
	/* R_SetupGL's far plane: gl_farclip clamped to 4096..262144, 16384 shipped */
	static const float fars[] = { 4096.0f, 16384.0f, 262144.0f };
	const float n = 4.0f;
	float f;
	int rev, r, i, fi;

	for (fi = 0; fi < 3; fi++)
	for (rev = 0; rev < 2; rev++)
	for (r = 0; r < 3; r++)
	{
		f = fars[fi];
		{
		float dmin = ranges[r][0], dmax = ranges[r][1], za = 0, zb = 0, cut, dslice;

		CHECK (DOF_DepthParams (n, f, rev, dmin, dmax, &za, &zb),
		       "DepthParams refused rev %d range %g..%g", rev, dmin, dmax);
		for (i = 0; i < (int)(sizeof(zs) / sizeof(zs[0])); i++)
		{
			double d, tol;
			float z;

			if (zs[i] > 0.95 * f)
				continue;
			d = window_depth (n, f, rev, dmin, dmax, zs[i]);
			z = DOF_LinearDepth ((float)d, za, zb);
			/* 24-bit depth is coarser than this anyway; and a float depth
			 * one ulp off moves z by about z^2 * ulp / near */
			tol = 2e-3 * zs[i] + 1e-2 + zs[i] * zs[i] * 4.0 * 1.2e-7 / n;
			CHECK (fabs (z - zs[i]) <= tol,
			       "far %g rev %d range %g..%g: depth of z=%g reads back as %g", f, rev, dmin, dmax, zs[i], z);
		}
		/* the far plane itself reads as the far plane */
		{
			float zf = DOF_LinearDepth ((float)window_depth (n, f, rev, dmin, dmax, f), za, zb);
			CHECK (zf >= 0.99f * f, "far %g rev %d range %g..%g: the far plane reads as %g", f, rev, dmin, dmax, zf);
			CHECK (!DOF_FocusCounts (zf, 5.7f, f), "far %g rev %d: a far-plane tap counts toward the focus", f, rev);
		}
		/* the clear value of the other half of a split range */
		if (dmax - dmin < 1.0f)
		{
			float other = (dmin > 0.0f) ? 0.0f : 1.0f;
			float z = DOF_LinearDepth (other, za, zb);
			double dfar = window_depth (n, f, rev, dmin, dmax, f);
			/* only the side that lies beyond the far plane is a clear value */
			if ((rev && other < dfar) || (!rev && other > dfar))
				CHECK (z >= f, "rev %d range %g..%g: clear depth %g reads as %g, nearer than far",
				       rev, dmin, dmax, other, z);
		}

		cut = DOF_ViewmodelCutoff (rev, dmin, dmax, za, zb);
		dslice = rev ? dmax - 0.3f * (dmax - dmin) : dmin + 0.3f * (dmax - dmin);
		CHECK (fabs (window_depth (n, f, rev, dmin, dmax, cut) - dslice) < 1e-5,
		       "rev %d range %g..%g: viewmodel cutoff %g is not the slice edge", rev, dmin, dmax, cut);
		CHECK (cut > n && cut < 8.0f,
		       "rev %d range %g..%g: viewmodel cutoff %g, want between the near plane and 8 units", rev, dmin, dmax, cut);
		/* every depth inside the viewmodel's slice reads as nearer than the cutoff */
		for (i = 0; i <= 10; i++)
		{
			float dv = rev ? dmax - 0.3f * (dmax - dmin) * i / 10.0f
				       : dmin + 0.3f * (dmax - dmin) * i / 10.0f;
			CHECK (DOF_LinearDepth (dv, za, zb) <= cut * 1.0001f,
			       "rev %d: viewmodel depth %g reads beyond the cutoff", rev, dv);
			CHECK (!DOF_FocusCounts (DOF_LinearDepth (dv, za, zb), cut, f),
			       "rev %d: a viewmodel tap counts toward the focus", rev);
		}
		}
	}
	f = 16384.0f;
	{
		float za = 0, zb = 0;
		CHECK (!DOF_DepthParams (0.0f, f, 0, 0, 1, &za, &zb), "DepthParams accepted near 0");
		CHECK (!DOF_DepthParams (n, n, 0, 0, 1, &za, &zb), "DepthParams accepted far == near");
		CHECK (!DOF_DepthParams (n, f, 1, 0.5f, 0.5f, &za, &zb), "DepthParams accepted an empty depth range");
	}

	/* circle of confusion */
	{
		const float vmcut = 5.7f;
		float focus, range, prev, c, z;

		for (focus = 32.0f; focus <= 4096.0f; focus *= 4.0f)
		for (range = 64.0f; range <= 1024.0f; range *= 4.0f)
		{
			CHECK (DOF_CoC (focus, focus, range, vmcut) == 0.0f, "CoC at the focus %g is not zero", focus);
			prev = 0.0f;
			for (z = focus; z < focus + 3.0f * range; z += range / 16.0f)
			{
				c = DOF_CoC (z, focus, range, vmcut);
				CHECK (c >= prev && c >= 0.0f && c <= 1.0f, "CoC behind the focus %g not monotonic at %g: %g after %g", focus, z, c, prev);
				prev = c;
			}
			CHECK (prev == 1.0f, "CoC %g units behind the focus is %g, not the full 1", 3.0f * range, prev);
			prev = 0.0f;
			for (z = focus; z > vmcut; z -= range / 64.0f)
			{
				c = DOF_CoC (z, focus, range, vmcut);
				CHECK (c >= prev && c >= 0.0f && c <= 1.0f, "CoC in front of the focus %g not monotonic at %g: %g after %g", focus, z, c, prev);
				prev = c;
			}
			CHECK (fabsf (DOF_CoC (focus + range, focus, range, vmcut) - 1.0f) < 1e-6f, "CoC at focus + range is not 1");
			CHECK (fabsf (DOF_CoC (focus + 0.5f * range, focus, range, vmcut) - 0.5f) < 1e-5f, "CoC at half the range is not 0.5");
			CHECK (DOF_CoC (focus + 100.0f * range, focus, range, vmcut) == 1.0f, "CoC far beyond the range is not clamped to 1");
			CHECK (DOF_CoC (DOF_BEYOND_FAR, focus, range, vmcut) == 1.0f, "CoC beyond the far plane is not 1");
		}
		CHECK (DOF_CoC (5.0f, 3000.0f, 512.0f, vmcut) == 0.0f, "the viewmodel is blurred");
		CHECK (DOF_CoC (vmcut, 3000.0f, 512.0f, vmcut) == 0.0f, "the viewmodel's edge is blurred");
		CHECK (DOF_CoC (vmcut + 1.0f, 3000.0f, 512.0f, vmcut) == 1.0f, "just past the viewmodel is not blurred");
		c = DOF_CoC (300.0f, 100.0f, 0.0f, vmcut);
		CHECK (c == 1.0f, "range 0 gives CoC %g, want 1 (clamped to DOF_RANGE_MIN)", c);
		c = DOF_CoC (100.5f, 100.0f, -5.0f, vmcut);
		CHECK (c == 0.5f, "negative range gives CoC %g, want 0.5", c);
	}

	/* blur radius */
	CHECK (fabsf (DOF_MaxCoCPixels (1.0f, 600) - 6.0f) < 1e-4f, "strength 1 at 600 lines is %g px, want 6", DOF_MaxCoCPixels (1.0f, 600));
	CHECK (fabsf (DOF_MaxCoCPixels (2.0f, 1080) - 21.6f) < 1e-3f, "strength 2 at 1080 lines is %g px", DOF_MaxCoCPixels (2.0f, 1080));
	CHECK (DOF_MaxCoCPixels (100.0f, 600) == DOF_MaxCoCPixels (DOF_STRENGTH_MAX, 600), "strength is not clamped at the top");
	CHECK (DOF_MaxCoCPixels (-1.0f, 600) == 0.0f, "negative strength blurs");
	CHECK (DOF_MaxCoCPixels (NAN, 600) == 0.0f, "NaN strength blurs");

	/* auto-focus ease */
	{
		float a, prev = 0.0f, dt;
		CHECK (DOF_FocusAlpha (0.0f) == 0.0f, "no time passed still moves the focus");
		CHECK (DOF_FocusAlpha (-1.0f) == 0.0f, "negative time moves the focus");
		CHECK (DOF_FocusAlpha (NAN) == 0.0f, "NaN time moves the focus");
		CHECK (DOF_FocusAlpha (DOF_FOCUS_RESET) == 1.0f, "a gap does not snap");
		CHECK (DOF_FocusAlpha (100.0f) == 1.0f, "a long gap does not snap");
		CHECK (fabsf (DOF_FocusAlpha (DOF_FOCUS_TAU) - (1.0f - expf (-1.0f))) < 1e-5f, "one time constant is not 1 - 1/e");
		for (dt = 0.001f; dt < DOF_FOCUS_RESET; dt += 0.001f)
		{
			a = DOF_FocusAlpha (dt);
			CHECK (a > prev && a < 1.0f, "ease at dt %g is %g after %g", dt, a, prev);
			prev = a;
		}
		/* at 72 fps the focus is most of the way there in a few frames */
		{
			float x = 0.0f;
			for (i = 0; i < 10; i++)
				x += (1.0f - x) * DOF_FocusAlpha (1.0f / 72.0f);
			CHECK (x > 0.6f && x < 0.9f, "10 frames at 72 fps ease %g of the way, want 0.6-0.9", x);
		}
	}

	/* the gather's weights, run over the shader's own disc: an in-focus pixel
	 * keeps its colour, a blurred one does not, and the blur grows from
	 * nothing continuously with the strength */
	{
		float maxcoc, prev_share = 1.0f;
		int k;

		for (k = 0; k <= 400; k++)
		{
			float share_focus, share_blur, wf = 0.0f, wb = 0.0f;

			maxcoc = k * 0.02f;	/* 0 .. 8 px */
			for (i = 0; i < DOF_TAPS; i++)
			{
				float rr = sqrtf ((i + 0.5f) / (float)DOF_TAPS) * maxcoc;
				/* in focus: this pixel and its neighbours all at the focus,
				 * or barely off it (a tenth of the range) */
				wf += DOF_TapWeight (0.0f, 0.0f, rr, 0);
				wf += DOF_TapWeight (0.1f * maxcoc, 0.0f, rr, 1);
				wf += DOF_TapWeight (0.1f * maxcoc, 0.0f, rr, 0);
				/* fully blurred: everything at the full circle */
				wb += DOF_TapWeight (maxcoc, maxcoc, rr, 0);
			}
			share_focus = 3.0f / (3.0f + wf);	/* three fields, one centre each */
			share_blur = 1.0f / (1.0f + wb);
			CHECK (share_focus >= 0.95f, "max circle %g px: an in-focus pixel keeps only %g of its colour", maxcoc, share_focus);
			CHECK (share_blur <= prev_share + 1e-6f, "max circle %g px: blur weakens as the circle grows (%g after %g)", maxcoc, share_blur, prev_share);
			CHECK (prev_share - share_blur <= 0.1f, "max circle %g px: the blur jumps by %g", maxcoc, prev_share - share_blur);
			if (k == 0)
				CHECK (share_blur == 1.0f, "strength 0 still mixes in taps");
			if (maxcoc >= 6.0f)
				CHECK (share_blur < 0.1f, "max circle %g px: a fully blurred pixel keeps %g of its colour", maxcoc, share_blur);
			prev_share = share_blur;
		}
		/* edges: an in-focus pixel takes nothing from a blurred background
		 * behind it, and a blurred foreground in front reaches over it */
		CHECK (DOF_TapWeight (6.0f, 0.0f, 2.0f, 1) == 0.0f, "a blurred background washes over an in-focus edge");
		CHECK (DOF_TapWeight (6.0f, 0.0f, 2.0f, 0) == 1.0f, "a blurred foreground does not reach over what is behind it");
	}

	/* auto-focus taps and step */
	{
		CHECK (DOF_FocusCounts (300.0f, 5.7f, f), "an ordinary tap does not count");
		CHECK (!DOF_FocusCounts (5.0f, 5.7f, f), "a viewmodel tap counts");
		CHECK (!DOF_FocusCounts (DOF_BEYOND_FAR, 5.7f, f), "a beyond-far tap counts");
		CHECK (DOF_FocusStep (300.0f, 0.0f, 0, 0.5f, f) == 300.0f, "no tap counting does not hold the focus");
		CHECK (DOF_FocusStep (300.0f, 0.0f, 0, 1.0f, f) == 300.0f, "no tap counting on a snap does not hold the focus");
		CHECK (DOF_FocusStep (300.0f, 1000.0f, 2, 1.0f, f) == 500.0f, "a snap is not the taps' mean");
		CHECK (fabsf (DOF_FocusStep (300.0f, 1000.0f, 2, 0.25f, f) - 350.0f) < 1e-3f, "the ease is not a mix");
		CHECK (DOF_FocusStep (300.0f, DOF_BEYOND_FAR, 1, 0.5f, f) <= f, "a beyond-far mean poisons the ease");
		CHECK (DOF_FocusStep (DOF_BEYOND_FAR, 0.0f, 0, 0.5f, f) <= f, "a beyond-far previous focus is held");
	}

	/* manual focus */
	CHECK (DOF_ManualFocus (0.0f) == 0.0f, "r_dof_focus 0 is not auto");
	CHECK (DOF_ManualFocus (-50.0f) == 0.0f, "negative r_dof_focus is not auto");
	CHECK (DOF_ManualFocus (0.25f) == DOF_FOCUS_MIN, "a tiny r_dof_focus is not clamped");
	CHECK (DOF_ManualFocus (300.0f) == 300.0f, "r_dof_focus 300 is not 300");

	printf ("%s\n", failures ? "BAD" : "GOOD");
	return 0;
}
'''


def behaviour(t, cc):
    with tempfile.TemporaryDirectory() as work:
        (Path(work) / "gl_dof_math.h").write_text(t[MATH])
        c = Path(work) / "dof.c"
        exe = Path(work) / "dof"
        c.write_text(HARNESS)
        r = subprocess.run([cc, "-std=gnu99", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                            "-I", work, "-o", str(exe), str(c), "-lm"], capture_output=True, text=True)
        if r.returncode:
            return ["%s no longer compiles on its own:\n%s" % (MATH, r.stderr[-2000:])]
        out = subprocess.run([str(exe)], capture_output=True, text=True).stdout
    if out.rstrip().endswith("GOOD"):
        return []
    errs = ["math: " + ln for ln in out.splitlines() if ln and ln != "BAD"]
    return errs or ["math: no verdict"]


def define(text, name):
    m = re.search(r"^#define\s+%s\s+(\S+)" % name, text, re.M)
    return m.group(1) if m else None


def num(s):
    return float(s.rstrip("f")) if s is not None else None


def source_checks(t):
    errs = []
    pp, sh, math, table, rmain = t[PP], t[SHADER], t[MATH], t[TABLE], t[RMAIN]

    # --- r_dof 0 is the frame it was: the cvar first, before anything ---
    on = function(pp, "static qboolean PP_DofOn (void)")
    if not on or not re.search(r"return\s+r_dof\.integer\s*!=\s*0\s*&&", on):
        errs.append("%s: PP_DofOn must test r_dof.integer first, so r_dof 0 costs one integer test" % PP)
    reads = len(re.findall(r"\br_dof\.(?:integer|value)\b", pp))
    if not on or reads != len(re.findall(r"\br_dof\.(?:integer|value)\b", on)):
        errs.append("%s: r_dof read outside PP_DofOn; every \"is DOF on\" goes through it" % PP)
    need = function(pp, "static qboolean PP_NeedsPostProcess (void)") or ""
    if "if(PP_DofOn())returntrue;" not in squash(need):
        errs.append("%s: PP_NeedsPostProcess must raise the chain for r_dof through PP_DofOn" % PP)
    uses = re.findall(r"\bPP_DofPass\s*\(\s*\)", pp)	# the definition says (void)
    end3d = function(pp, "void GL_PostProcess_End3D (void)") or ""
    if len(uses) != 1 or "dof_done=PP_DofOn()&&PP_DofPass();" not in squash(end3d):
        errs.append("%s: PP_DofPass must run once, from End3D, behind PP_DofOn: "
                    "`dof_done = PP_DofOn () && PP_DofPass ();`" % PP)
    sq = squash(end3d)
    i_hiz, i_dof, i_vp = sq.find("R_BuildHiZForNextFrame();"), sq.find("dof_done=PP_DofOn()"), sq.find("glwidth=pp_saved_glwidth;")
    if not (0 <= i_hiz < i_dof < i_vp):
        errs.append("%s: End3D's DOF pass must follow the MSAA resolve and Hi-Z and precede the 2D's native target" % PP)
    # auto exposure (#1304 P1) names End3D's scene scene_tex, for both copies
    if "scene_tex=dof_done?dof_tex:pp_color_tex;" not in sq or "PP_BlitWith3DEffects(scene_tex," not in sq or \
       "GLuintsrc=dof_done?dof_fbo:(pp_samples>1)?pp_resolve_fbo:pp_fbo;" not in sq:
        errs.append("%s: End3D must hand dof_tex/dof_fbo on only when the pass ran, pp_color_tex/pp_fbo otherwise" % PP)
    create = function(pp, "static qboolean PP_CreateDofFBOs (int width, int height, int samples)") or ""
    g = re.search(r"if\s*\(\s*!\s*PP_DofOn\s*\(\s*\)\s*\)\s*return\s+true\s*;", create)
    first_alloc = min([x for x in (create.find("R_Gen"), create.find("PP_CreateTarget (")) if x >= 0] or [-1])
    if not g or first_alloc < 0 or g.start() > first_alloc:
        errs.append("%s: PP_CreateDofFBOs must return before any allocation when PP_DofOn is false" % PP)
    for site in ("PP_CreateDofFBOs(width, height, samples);", "PP_CreateDofFBOs(width, height, 0);"):
        if site not in pp:
            errs.append("%s: PP_CreateFBO does not build DOF beside bloom (%s)" % (PP, site))
    if "PP_DeleteDofFBOs();" not in squash(function(pp, "static void PP_DeleteFBO (void)") or ""):
        errs.append("%s: PP_DeleteFBO must free the DOF targets" % PP)
    changed = function(pp, "static void PP_DofChanged (cvar_t *var)") or ""
    if not re.search(r"Cvar_SetCallback\s*\(\s*&r_dof\s*,\s*PP_DofChanged\s*\)", pp) or \
       "PP_FormatChanged(var);" not in squash(changed):
        errs.append("%s: r_dof needs PP_DofChanged -> PP_FormatChanged, or a toggle neither builds nor frees "
                    "its targets" % PP)
    if "if(var->integer&&pp_initialized&&!dof_prog)Con_Printf(" not in squash(changed):
        errs.append("%s: PP_DofChanged must say when r_dof is set where it cannot run" % PP)

    # --- the cvars ---
    want = {"r_dof": "0", "r_dof_focus": "0", "r_dof_range": "512", "r_dof_strength": "1"}
    for name, val in want.items():
        if not re.search(r'cvar_t\s+%s\s*=\s*\{\s*"%s"\s*,\s*"%s"\s*,\s*CVAR_ARCHIVE\s*\}' % (name, name, re.escape(val)), pp):
            errs.append('%s: %s must be archived with default "%s"' % (PP, name, val))
        if not re.search(r"Cvar_RegisterVariable\s*\(\s*&%s\s*\)" % name, pp):
            errs.append("%s: %s is never registered" % (PP, name))

    # --- every tier (Desktop GL, GLES3/WebGL2, SDL_GPU -gpu) + float_color_buffer auto-focus gating ---
    nocomment = lambda x: re.sub(r"/\*.*?\*/", "", x or "", flags=re.S)
    init = function(pp, "static void PP_InitDofShader (void)") or ""
    s = squash(nocomment(init))
    if "USE_GLES" in s or "dof_prog=R_Program_Create(RPROG_DOF);" not in s:
        errs.append("%s: PP_InitDofShader must build RPROG_DOF on every tier (including USE_GLES)" % PP)
    if ('#ifdefUSE_SDL_GPUif(R_GPU())RG_UniformBlockRegister("DofParams",&dof_params,sizeof(dof_params));'
            'else#endif{glGenBuffers_fp(1,&dof_ubo);') not in s:
        errs.append("%s: PP_InitDofShader must register DofParams under -gpu and keep dof_ubo 0 there" % PP)
    push = squash(nocomment(function(pp, "static void PP_PushDofParams (void)")))
    if '#ifdefUSE_SDL_GPUif(R_GPU()){RG_UniformBlockFlushed("DofParams");return;}#endif' not in push:
        errs.append("%s: PP_PushDofParams must flush DofParams and return under -gpu" % PP)
    creates = squash(nocomment(create))
    if ("if(gl_renderer_caps.float_color_buffer){for(i=0;i<2;i++){"
            "if(!PP_CreateTarget(&dof_focus_fbo[i],&dof_focus_tex[i],GL_R32F,GL_RED,GL_FLOAT,1,1,GL_NEAREST,&focus_init))gotofail;}}") not in creates:
        errs.append("%s: PP_CreateDofFBOs must gate R32F auto-focus targets on gl_renderer_caps.float_color_buffer" % PP)
    if "if(samples>1){#ifdefUSE_SDL_GPUif(!R_GPU())#endif{" not in creates:
        errs.append("%s: PP_CreateDofFBOs must skip MSAA depth copy target creation under -gpu" % PP)
    target = squash(nocomment(function(pp, "static qboolean PP_CreateTarget (")))
    if ("R_TexImage2D(GL_TEXTURE_2D,*tex,0,ifmt,w,h,fmt,type,NULL);"
            "if(pixels)R_TexSubImage2D(GL_TEXTURE_2D,*tex,0,0,0,w,h,fmt,type,pixels);") not in target:
        errs.append("%s: PP_CreateTarget must allocate dataless storage (NULL) before R_TexSubImage2D so -gpu marks it COLOR_TARGET" % PP)
    row = table.find("[RPROG_DOF]")
    stack = []	# [directive, in its #else]
    for ln in table[:max(row, 0)].splitlines():
        d = ln.strip()
        if re.match(r"#\s*if", d):
            stack.append([re.sub(r"\s+", " ", d), False])
        elif re.match(r"#\s*el", d) and stack:
            stack[-1][1] = True
        elif re.match(r"#\s*endif", d) and stack:
            stack.pop()
    if row < 0 or ["#ifndef USE_GLES", False] in stack or ["#ifdef USE_GLES", True] in stack:
        errs.append("%s: the RPROG_DOF row must be outside #ifndef USE_GLES (every tier)" % TABLE)
    if not re.search(r'\[RPROG_DOF\]\s*=\s*\{\s*"dof",\s*RPROG_LINK_PLAIN,\s*\{\s*'
                     r'\{\s*PP_VERT_HEADER,\s*sbloom_vert,\s*"sbloom\.vert"\s*\},\s*'
                     r'\{\s*PP_FRAG_HEADER,\s*sdof_frag,\s*"sdof\.frag"\s*\}\s*\}\s*\}', table):
        errs.append("%s: no RPROG_DOF row of sbloom_vert + sdof_frag" % TABLE)

    # --- the shader is the header's arithmetic ---
    if define(sh, "DOF_TAPS") != define(math, "DOF_TAPS"):
        errs.append("%s DOF_TAPS %s != %s's %s" % (SHADER, define(sh, "DOF_TAPS"), MATH, define(math, "DOF_TAPS")))
    if num(define(sh, "GOLDEN_ANGLE")) is None or abs(num(define(sh, "GOLDEN_ANGLE")) - 2.39996323) > 1e-6:
        errs.append("%s: GOLDEN_ANGLE is not pi * (3 - sqrt 5)" % SHADER)
    ssh = squash(sh)
    rmin = num(define(math, "DOF_RANGE_MIN"))
    for frag, what in (
        ("floatz=u_zb/(u_za-texelFetch(u_depth,p,0).r);return(z>0.0)?z:1.0e30;", "DOF_LinearDepth, with beyond-far"),
        ("if(z<=u_vmcut)return0.0;", "DOF_CoC's viewmodel test"),
        ("returnclamp(abs(z-focus)/max(u_range,%s),0.0,1.0);" % (repr(rmin) if rmin is not None else "?"), "DOF_CoC's ramp and DOF_RANGE_MIN"),
        ("floatr=sqrt((float(i)+0.5)/float(DOF_TAPS))*u_maxcoc;", "the disc's even-area radii"),
        ("floatw=clamp(coc-r,0.0,1.0);", "DOF_TapWeight: a tap counting only as far as its circle reaches past it"),
        ("vec2uv=InView(v_uv+vec2(cos(th),sin(th))*r*rcp,rcp);", "the gather's taps held inside the 3D view"),
        ("returnclamp(uv,u_view.xy+0.5*rcp,u_view.zw-0.5*rcp);", "InView's clamp to the view's texels"),
        ("floatz=LinearDepth(Texel(InView(u_center+taps[i]*rcp,rcp),size));", "the focus taps held inside the 3D view"),
        ("if(z>u_vmcut&&z<u_zfar*0.99){sum+=z;n+=1.0;}", "DOF_FocusCounts: the viewmodel and the far plane left out"),
        ("floattarget=min((n>0.0)?sum/n:prev,u_zfar);", "DOF_FocusStep: the previous focus held, the target held to the far plane"),
        ("floatprev=min(texelFetch(u_focus,ivec2(0,0),0).r,u_zfar);", "DOF_FocusStep: the previous focus held to the far plane"),
        ("if(z>z0)coc=min(coc,coc0*2.0);", "the background held to the pixel's own circle"),
        ("floatf=(u_alpha>=1.0)?target:mix(prev,target,u_alpha);", "the focus ease, snapping at 1"),
    ):
        if frag not in ssh:
            errs.append("%s: lost %s" % (SHADER, what))
    if num(define(math, "DOF_BEYOND_FAR")) != 1.0e30:
        errs.append("%s: DOF_BEYOND_FAR must stay the shader's 1.0e30" % MATH)
    m = re.search(r"uniform\s+DofParams\s*\{([^}]*)\}", sh)
    if not m or len(re.findall(r"\bvec4\b", m.group(1))) != 4 or \
       "COMPILE_TIME_ASSERT(dofparams_size, sizeof(dof_params_t) == 64);" not in pp:
        errs.append("DofParams must be four vec4 in %s and 64 bytes in %s" % (SHADER, PP))
    if not re.search(r"#define\s+u_zfar\s+u_dof1\.z\b", sh) or not re.search(r"#define\s+u_view\s+u_dof3\b", sh):
        errs.append("%s: u_zfar must be u_dof1.z and u_view u_dof3, as PP_DofPass fills them" % SHADER)

    # --- PP_DofPass hands the shader the projection and view it drew with ---
    dp = squash(nocomment(function(pp, "static qboolean PP_DofPass (void)")))
    for frag, what in (
        ("if(!dof_fbo||pp_width<=0||pp_height<=0)returnfalse;", "dof_fbo check without blocking manual focus on focus FBOs"),
        ("if(focus_fixed<=0.0f&&(!dof_focus_fbo[0]||!dof_focus_fbo[1]))returnfalse;", "auto-focus gate when float focus FBOs are absent"),
        ("R_BindTextureSlot(2,dof_focus_tex[dof_focus_cur]?dof_focus_tex[dof_focus_cur]:pp_color_tex);", "fallback 2D texture on unit 2 for manual focus without float_color_buffer"),
        ("if(pp_samples>1){#ifdefUSE_SDL_GPUif(R_GPU())returnfalse;#endif", "MSAA skip under -gpu"),
        ("#ifdefUSE_SDL_GPUif(R_GPU()&&!RG_DepthSampled())returnfalse;#endif", "RG_DepthSampled gate under -gpu"),
        ("qbooleanreversed=gl_clipcontrol_able;", "reversed-Z from gl_clipcontrol_able"),
        ("DOF_DepthParams(4.0f,zfar,reversed,gldepthmin,gldepthmax,&za,&zb)", "the live depth range"),
        ("DOF_ViewmodelCutoff(reversed,gldepthmin,gldepthmax,za,zb);", "the viewmodel cutoff from the same range"),
        ("dof_params.p1[2]=zfar;", "the far plane for the focus pass"),
        ("dof_params.p2[0]=(r_refdef.vrect.x+r_refdef.vrect.width*0.5f)/(float)vid.width;", "the crosshair's x"),
        ("dof_params.p2[1]=1.0f-(r_refdef.vrect.y+r_refdef.vrect.height*0.5f)/(float)vid.height;",
         "the crosshair's y, flipped to GL's bottom-up"),
        ("dof_params.p3[0]=r_refdef.vrect.x/(float)vid.width;", "the view's left edge"),
        ("dof_params.p3[1]=1.0f-(r_refdef.vrect.y+r_refdef.vrect.height)/(float)vid.height;", "the view's bottom edge, flipped"),
        ("dof_params.p3[2]=(r_refdef.vrect.x+r_refdef.vrect.width)/(float)vid.width;", "the view's right edge"),
        ("dof_params.p3[3]=1.0f-r_refdef.vrect.y/(float)vid.height;", "the view's top edge, flipped"),
    ):
        if frag not in dp:
            errs.append("%s: PP_DofPass lost %s" % (PP, what))

    # --- DOF_DepthParams is GL_Frustum's projection ---
    gm = squash(nocomment(function(t[MATRIX], "void GL_Frustum (")))
    dm = squash(nocomment(function(math, "static inline int DOF_DepthParams (")))
    for gl, mine, what in (
        ("f[10]=(float)(znear/(zfar-znear));", "p22=znear/((double)zfar-znear);", "reversed P22"),
        ("f[14]=(float)(zfar*znear/(zfar-znear));", "p23=(double)zfar*znear/((double)zfar-znear);", "reversed P23"),
        ("f[10]=(float)(-(zfar+znear)/(zfar-znear));", "p22=-((double)zfar+znear)/((double)zfar-znear);", "forward P22"),
        ("f[14]=(float)(-2.0*zfar*znear/(zfar-znear));", "p23=-2.0*zfar*znear/((double)zfar-znear);", "forward P23"),
    ):
        if gl not in gm or mine not in dm:
            errs.append("%s's %s and %s's DOF_DepthParams disagree" % (MATRIX, what, MATH))
    if "if(gl_clipcontrol_able){f[10]=(float)(znear/" not in gm or "if(reversed){p22=znear/" not in dm:
        errs.append("%s and %s pick reversed-Z differently" % (MATRIX, MATH))

    # --- the constants it shares with gl_rmain.c ---
    if define(rmain, "NEARCLIP") != "4" or "DOF_DepthParams (4.0f, zfar," not in pp:
        errs.append("%s's near plane (NEARCLIP %s) and the DOF pass's 4.0f disagree" % (RMAIN, define(rmain, "NEARCLIP")))
    for lo_hi in ("4096", "262144"):
        # The frame gate compares GL_Frustum's clamped far plane at both bounds.
        if lo_hi + ".0f" not in (function(pp, "static qboolean PP_DofPass (void)") or ""):
            errs.append("%s: PP_DofPass's far clamp lost %s" % (PP, lo_hi))
    vm = function(rmain, "static void R_GunDepthRange (void)") or ""
    slice_ = num(define(math, "DOF_VIEWMODEL_SLICE"))
    if not re.search(r"gldepthmax\s*-\s*0\.3\s*\*", vm) or not re.search(r"gldepthmin\s*\+\s*0\.3\s*\*", vm) or slice_ != 0.3:
        errs.append("%s DOF_VIEWMODEL_SLICE %s and R_GunDepthRange's 0.3 slice disagree" % (MATH, slice_))
    return errs


def run(t, cc):
    return source_checks(t) + behaviour(t, cc)


MUTANTS = [
    # the math
    ("linearisation inverted", MATH, "float	z = zb / (za - d);", "float	z = zb / (d - za);"),
    ("depth range not folded in", MATH, "*za = (float)(a * range + dmin);", "*za = (float)a;"),
    ("reversed-Z treated as forward", MATH, "\tif (reversed)\n\t{\n\t\tp22", "\tif (0)\n\t{\n\t\tp22"),
    ("beyond-far reads as near", MATH, "return (z > 0.0f) ? z : DOF_BEYOND_FAR;", "return z;"),
    ("viewmodel slice on the wrong side", MATH, "float	d = reversed ? dmax - DOF_VIEWMODEL_SLICE * range",
     "float	d = !reversed ? dmax - DOF_VIEWMODEL_SLICE * range"),
    ("viewmodel blurred", MATH, "\tif (z <= vmcut)\n\t\treturn 0.0f;\n", ""),
    ("CoC not clamped", MATH, "return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);", "return t;"),
    ("CoC signed", MATH, "t = fabsf (z - focus) / range;", "t = (z - focus) / range;"),
    ("CoC never zero at focus", MATH, "t = fabsf (z - focus) / range;", "t = fabsf (z - focus) / range + 0.01f;"),
    ("range unclamped", MATH, "\tif (range < DOF_RANGE_MIN)\n\t\trange = DOF_RANGE_MIN;\n", ""),
    ("strength unclamped", MATH, "\telse if (strength > DOF_STRENGTH_MAX)\n\t\tstrength = DOF_STRENGTH_MAX;\n", ""),
    ("ease never snaps", MATH, "\tif (dt >= DOF_FOCUS_RESET)\n\t\treturn 1.0f;\n", ""),
    ("ease too slow", MATH, "#define DOF_FOCUS_TAU		0.1f", "#define DOF_FOCUS_TAU		1.0f"),
    ("manual focus unclamped", MATH, "return cvar < DOF_FOCUS_MIN ? DOF_FOCUS_MIN : cvar;", "return cvar;"),
    # r_dof 0
    ("PP_DofOn checks the program first", PP, "return r_dof.integer != 0 && dof_prog != 0;",
     "return dof_prog != 0 && r_dof.integer != 0;"),
    ("chain not raised", PP, "\tif (PP_DofOn ())\n\t\treturn true;\n", ""),
    ("pass not gated", PP, "dof_done = PP_DofOn () && PP_DofPass ();", "dof_done = PP_DofPass ();"),
    ("pass after the native target", PP,
     "\tdof_done = PP_DofOn () && PP_DofPass ();\n\n\t/* Restore native viewport */\n\tglwidth = pp_saved_glwidth;\n\tglheight = pp_saved_glheight;",
     "\t/* Restore native viewport */\n\tglwidth = pp_saved_glwidth;\n\tglheight = pp_saved_glheight;\n\tdof_done = PP_DofOn () && PP_DofPass ();"),
    ("blit ignores the result", PP, "GLuint src = dof_done ? dof_fbo : (pp_samples > 1) ? pp_resolve_fbo : pp_fbo;",
     "GLuint src = (pp_samples > 1) ? pp_resolve_fbo : pp_fbo;"),
    ("blit always takes the result", PP, "GLuint src = dof_done ? dof_fbo : (pp_samples > 1) ? pp_resolve_fbo : pp_fbo;",
     "GLuint src = dof_fbo ? dof_fbo : (pp_samples > 1) ? pp_resolve_fbo : pp_fbo;"),
    ("targets made at r_dof 0", PP, "\tPP_DeleteDofFBOs ();\n\n\tif (!PP_DofOn ())\n\t\treturn true;\n",
     "\tPP_DeleteDofFBOs ();\n"),
    ("not freed with the scene", PP, "\tPP_DeleteBloomFBOs();\n\tPP_DeleteDofFBOs();\n", "\tPP_DeleteBloomFBOs();\n"),
    ("toggle does not rebuild", PP, "\tCvar_SetCallback(&r_dof, PP_DofChanged);\n", ""),
    ("toggle does not raise the rebuild", PP, "\tPP_FormatChanged (var);\n\tif (var->integer", "\tif (var->integer"),
    ("inert tier stays silent", PP, "\tif (var->integer && pp_initialized && !dof_prog)\n\t\tCon_Printf",
     "\tif (0)\n\t\tCon_Printf"),
    ("default on", PP, 'cvar_t	r_dof = {"r_dof", "0", CVAR_ARCHIVE};', 'cvar_t	r_dof = {"r_dof", "1", CVAR_ARCHIVE};'),
    ("gated off on GLES", PP, "\tdof_prog = R_Program_Create (RPROG_DOF);",
     "#ifndef USE_GLES\n\tdof_prog = R_Program_Create (RPROG_DOF);\n#endif"),
    ("auto-focus targets ungated by float_color_buffer", PP,
     "\tif (gl_renderer_caps.float_color_buffer)\n\t{\n\t\tfor (i = 0; i < 2; i++)",
     "\tif (1)\n\t{\n\t\tfor (i = 0; i < 2; i++)"),
    ("auto-focus runs without focus FBOs", PP,
     "\tif (focus_fixed <= 0.0f && (!dof_focus_fbo[0] || !dof_focus_fbo[1]))\n\t\treturn false;\n", ""),
    ("manual focus blocked without focus FBOs", PP,
     "\tif (!dof_fbo || pp_width <= 0 || pp_height <= 0)\n\t\treturn false;\n",
     "\tif (!dof_fbo || !dof_focus_fbo[0] || !dof_focus_fbo[1] || pp_width <= 0 || pp_height <= 0)\n\t\treturn false;\n"),
    ("blur pass leaves unit 2 unbound without float_color_buffer", PP,
     "R_BindTextureSlot (2, dof_focus_tex[dof_focus_cur] ? dof_focus_tex[dof_focus_cur] : pp_color_tex);",
     "R_BindTextureSlot (2, dof_focus_tex[dof_focus_cur]);"),
    ("DofParams not registered under -gpu", PP,
     '\t\tRG_UniformBlockRegister ("DofParams", &dof_params, sizeof(dof_params));\n', "\t\t;\n"),
    ("DofParams not flushed under -gpu", PP,
     '\t\tRG_UniformBlockFlushed ("DofParams");\n', ""),
    ("MSAA depth target created under -gpu", PP,
     "#ifdef USE_SDL_GPU\n\t\tif (!R_GPU ())\n#endif\n\t\t{\n\t\t\t/* The blit destination",
     "\t\t{\n\t\t\t/* The blit destination"),
    ("MSAA pass not skipped under -gpu", PP,
     "\tif (pp_samples > 1)\n\t{\n#ifdef USE_SDL_GPU\n\t\tif (R_GPU ())\n\t\t\treturn false;\n#endif\n\t\t/* Sample 0",
     "\tif (pp_samples > 1)\n\t{\n\t\t/* Sample 0"),
    ("RG_DepthSampled not checked under -gpu", PP,
     "#ifdef USE_SDL_GPU\n\tif (R_GPU () && !RG_DepthSampled ())\n\t\treturn false;\n#endif\n", ""),
    ("PP_CreateTarget uploads initial pixels in TexImage2D", PP,
     "\tR_TexImage2D (GL_TEXTURE_2D, *tex, 0, ifmt, w, h, fmt, type, NULL);\n\tif (pixels)\n\t\tR_TexSubImage2D (GL_TEXTURE_2D, *tex, 0, 0, 0, w, h, fmt, type, pixels);",
     "\tR_TexImage2D (GL_TEXTURE_2D, *tex, 0, ifmt, w, h, fmt, type, pixels);"),
    ("near plane drifts", PP, "DOF_DepthParams (4.0f, zfar,", "DOF_DepthParams (8.0f, zfar,"),
    # the shader
    ("shader CoC unclamped", SHADER, "return clamp(abs(z - focus) / max(u_range, 1.0), 0.0, 1.0);",
     "return abs(z - focus) / max(u_range, 1.0);"),
    ("shader blurs the viewmodel", SHADER, "    if (z <= u_vmcut)\n        return 0.0;\n", ""),
    ("shader bleeds sharp pixels", SHADER, "float w = clamp(coc - r, 0.0, 1.0);", "float w = 1.0;"),
    ("shader weight back to +1", SHADER, "float w = clamp(coc - r, 0.0, 1.0);", "float w = clamp(coc - r + 1.0, 0.0, 1.0);"),
    ("tap weight +1 (in-focus pixels mix)", MATH, "\tw = coc - r;\n", "\tw = coc - r + 1.0f;\n"),
    ("tap weight +0.5", MATH, "\tw = coc - r;\n", "\tw = coc - r + 0.5f;\n"),
    ("tap weight ignores the reach", MATH, "\tw = coc - r;\n", "\tw = coc;\n"),
    ("tap weight background unclamped", MATH, "\tif (behind && coc > 2.0f * coc0)\n\t\tcoc = 2.0f * coc0;\n", ""),
    ("focus counts the viewmodel", MATH, "return z > vmcut && z < zfar * 0.99f;", "return z < zfar * 0.99f;"),
    ("focus counts the far plane", MATH, "return z > vmcut && z < zfar * 0.99f;", "return z > vmcut;"),
    ("focus forgets with no taps", MATH, "float	target = (n > 0) ? sum / (float)n : prev;", "float	target = (n > 0) ? sum / (float)n : 0.0f;"),
    ("focus target unclamped", MATH, "\tif (target > zfar)\n\t\ttarget = zfar;\n", ""),
    ("shader focus counts the viewmodel", SHADER, "if (z > u_vmcut && z < u_zfar * 0.99) {", "if (z < u_zfar * 0.99) {"),
    ("shader focus counts the far plane", SHADER, "if (z > u_vmcut && z < u_zfar * 0.99) {", "if (z > u_vmcut) {"),
    ("shader focus forgets with no taps", SHADER, "float target = min((n > 0.0) ? sum / n : prev, u_zfar);",
     "float target = min((n > 0.0) ? sum / n : 0.0, u_zfar);"),
    ("shader focus target unclamped", SHADER, "float target = min((n > 0.0) ? sum / n : prev, u_zfar);",
     "float target = (n > 0.0) ? sum / n : prev;"),
    ("shader gather leaves the view", SHADER, "vec2 uv = InView(v_uv + vec2(cos(th), sin(th)) * r * rcp, rcp);",
     "vec2 uv = v_uv + vec2(cos(th), sin(th)) * r * rcp;"),
    ("shader focus leaves the view", SHADER, "LinearDepth(Texel(InView(u_center + taps[i] * rcp, rcp), size));",
     "LinearDepth(Texel(u_center + taps[i] * rcp, size));"),
    ("crosshair y not flipped", PP, "dof_params.p2[1] = 1.0f - (r_refdef.vrect.y", "dof_params.p2[1] = (r_refdef.vrect.y"),
    ("view bottom not flipped", PP, "dof_params.p3[1] = 1.0f - (r_refdef.vrect.y + r_refdef.vrect.height)",
     "dof_params.p3[1] = (r_refdef.vrect.y + r_refdef.vrect.height)"),
    ("far plane not passed", PP, "dof_params.p1[2] = zfar;", "dof_params.p1[2] = 0.0f;"),
    ("always forward-Z", PP, "qboolean	reversed = gl_clipcontrol_able;", "qboolean	reversed = false;"),
    ("depth range ignored", PP, "DOF_DepthParams (4.0f, zfar, reversed, gldepthmin, gldepthmax, &za, &zb)",
     "DOF_DepthParams (4.0f, zfar, reversed, 0.0f, 1.0f, &za, &zb)"),
    ("viewmodel cutoff off the range", PP, "DOF_ViewmodelCutoff (reversed, gldepthmin, gldepthmax, za, zb)",
     "DOF_ViewmodelCutoff (reversed, 0.0f, 1.0f, za, zb)"),
    ("GL_Frustum's reversed P22 drifts", MATRIX, "f[10] = (float)(znear / (zfar - znear));", "f[10] = (float)(zfar / (zfar - znear));"),
    ("GL_Frustum's forward P23 drifts", MATRIX, "f[14] = (float)(-2.0 * zfar * znear / (zfar - znear));",
     "f[14] = (float)(-zfar * znear / (zfar - znear));"),
    ("shader background over the foreground", SHADER, "        if (z > z0)\n            coc = min(coc, coc0 * 2.0);\n", ""),
    ("shader taps drift", SHADER, "#define DOF_TAPS	16", "#define DOF_TAPS	12"),
    ("shader ease never snaps", SHADER, "float f = (u_alpha >= 1.0) ? target : mix(prev, target, u_alpha);",
     "float f = mix(prev, target, u_alpha);"),
    ("row desktop-only on GLES", TABLE,
     '\t[RPROG_DOF] = { "dof", RPROG_LINK_PLAIN, {\n'
     '\t\t{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },\n'
     '\t\t{ PP_FRAG_HEADER, sdof_frag, "sdof.frag" } } },\n',
     '#ifndef USE_GLES\n'
     '\t[RPROG_DOF] = { "dof", RPROG_LINK_PLAIN, {\n'
     '\t\t{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" },\n'
     '\t\t{ PP_FRAG_HEADER, sdof_frag, "sdof.frag" } } },\n'
     '#endif\n'),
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
    t = {rel: (ROOT / rel).read_text(errors="replace") for rel in FILES}
    errs = run(t, cc)
    if not errs and "--no-mutants" not in sys.argv:
        errs = mutants(t, cc)
    for e in errs:
        print("FAIL:", e)
    if errs:
        return 1
    print("test_dof: OK (depth linearisation, viewmodel cutoff, CoC, blur radius and focus ease checked; "
          "shader and gl_rmain.c pinned; r_dof 0 takes no pass; %d mutants caught)"
          % (0 if "--no-mutants" in sys.argv else len(MUTANTS)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
