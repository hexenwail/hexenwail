/* gl_pipeline.c -- render pipeline state objects and the GL state shadow
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "sdl_inc.h"
#include "gl_pipeline.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"
#endif

/* Every GL call in this module goes through RP_GL.  Under -gpu (#340 P1c)
 * there is no GL context: the shadow below IS the draw state, and the
 * SDL_GPU backend builds each draw's pipeline object from it
 * (R_PipelineState), so the call is skipped and only the shadow moves.
 * tools/test_rg_sources.py holds that no GL call here escapes it. */
#ifdef USE_SDL_GPU
#define RP_GL(call)	do { if (!R_GPU ()) { call; } } while (0)
#else
#define RP_GL(call)	do { call; } while (0)
#endif

/* glBlendFunci is GL 4.0 and is not in WebGL2, where gl_func.h makes it a
 * no-op function-like macro that cannot be tested as a value.  Same shape as
 * HW_OIT_HAS_BLEND_FUNCI in gl_postprocess.c. */
#ifdef USE_GLES
#define RP_DESKTOP	0
#define RP_HAS_BLEND_FUNCI	0
#else
#define RP_DESKTOP	1
#define RP_HAS_BLEND_FUNCI	(glBlendFunci_fp != NULL)
#endif

/* The render thread is the sole owner. Rust initializes the shadow to
 * GL defaults and applies each transition before we enter the driver.
 * No GL call (or possible engine error) runs on a Rust stack. */
#ifdef __EMSCRIPTEN__
extern rpipestate_t *h2_rs_shadow_ptr (void);
#define rp (*h2_rs_shadow_ptr ())
#else
extern rpipestate_t h2_rs_shadow;
#define rp h2_rs_shadow
#endif
extern void h2_rs_reset (rpipestate_t *);
extern int h2_rs_blend (rpipestate_t *, int);
extern int h2_rs_blend_func (rpipestate_t *, GLenum, GLenum);
extern int h2_rs_blend_index (rpipestate_t *, int, GLuint, GLenum, GLenum);
extern int h2_rs_depth_test (rpipestate_t *, int);
extern int h2_rs_depth_mask (rpipestate_t *, int);
extern int h2_rs_depth_func (rpipestate_t *, GLenum);
extern int h2_rs_range (rpipestate_t *, double, double);
extern int h2_rs_cull (rpipestate_t *, int);
extern int h2_rs_face (rpipestate_t *, GLenum);
extern int h2_rs_offset (rpipestate_t *, int, int, float, float);
extern int h2_rs_polygon (rpipestate_t *, GLenum);
extern int h2_rs_stencil (rpipestate_t *, int);
extern int h2_rs_stencil_func (rpipestate_t *, GLenum, GLint, GLuint);
extern int h2_rs_stencil_op (rpipestate_t *, GLenum, GLenum, GLenum);
extern int h2_rs_color_mask (rpipestate_t *, int, int, int, int);
extern int h2_rs_coverage (rpipestate_t *, int);
extern int h2_rs_sample_shading (float, int, int);
extern int h2_rs_program (rpipestate_t *, GLuint);
extern void h2_rs_forget_program (rpipestate_t *);
extern int h2_rs_bind_pipeline (rpipestate_t *, const rpipeline_t *, int);

_Static_assert(sizeof(qboolean) == 4 && RP_MAX_BLEND_TARGETS == 2, "Rust pipeline layout");

static void RP_Toggle (GLenum cap, qboolean on)
{
	if (on)
		RP_GL (glEnable_fp (cap));
	else
		RP_GL (glDisable_fp (cap));
}

/* ------------------------------------------------------------------ */
/* Blending                                                            */
/* ------------------------------------------------------------------ */

void R_SetBlend (qboolean enable)
{
	if (h2_rs_blend (&rp, enable))
		RP_Toggle (GL_BLEND, rp.blend);
}

void R_SetBlendFunc (GLenum src, GLenum dst)
{
	if (h2_rs_blend_func (&rp, src, dst))
		RP_GL (glBlendFunc_fp (src, dst));
}

void R_SetBlendFuncIndexed (GLuint buf, GLenum src, GLenum dst)
{
	if (h2_rs_blend_index (&rp, RP_HAS_BLEND_FUNCI, buf, src, dst))
	{
		RP_GL (glBlendFunci_fp (buf, src, dst));
	}
}

/* ------------------------------------------------------------------ */
/* Depth                                                               */
/* ------------------------------------------------------------------ */

void R_SetDepthTest (qboolean enable)
{
	if (h2_rs_depth_test (&rp, enable))
		RP_Toggle (GL_DEPTH_TEST, rp.depth_test);
}

void R_SetDepthMask (qboolean enable)
{
	if (h2_rs_depth_mask (&rp, enable))
		RP_GL (glDepthMask_fp (rp.depth_mask ? GL_TRUE : GL_FALSE));
}

void R_SetDepthFunc (GLenum func)
{
	if (h2_rs_depth_func (&rp, func))
		RP_GL (glDepthFunc_fp (func));
}

void R_SetDepthRange (double znear, double zfar)
{
	if (h2_rs_range (&rp, znear, zfar))
		RP_GL (glDepthRange_fp (znear, zfar));
}

/* ------------------------------------------------------------------ */
/* Rasteriser                                                          */
/* ------------------------------------------------------------------ */

void R_SetCull (qboolean enable)
{
	if (h2_rs_cull (&rp, enable))
		RP_Toggle (GL_CULL_FACE, rp.cull);
}

void R_SetCullFace (GLenum face)
{
	if (h2_rs_face (&rp, face))
		RP_GL (glCullFace_fp (face));
}

qboolean R_GetCull (void)
{
	return rp.cull;
}

qboolean R_GetBlend (void)
{
	return rp.blend;
}

qboolean R_GetDepthMask (void)
{
	return rp.depth_mask;
}

void R_GetDepthRange (double *znear, double *zfar)
{
	if (znear) *znear = rp.depth_near;
	if (zfar)  *zfar  = rp.depth_far;
}

qboolean R_GetDepthTest (void)
{
	return rp.depth_test;
}

GLenum R_GetDepthFunc (void)
{
	return rp.depth_func;
}

GLenum R_GetCullFace (void)
{
	return rp.cull_face;
}

qboolean R_GetStencilTest (void)
{
	return rp.stencil_test;
}

qboolean R_GetPolygonOffsetFill (float *factor, float *units)
{
	if (factor) *factor = rp.poly_factor;
	if (units)  *units  = rp.poly_units;
	return rp.poly_offset_fill;
}

/* The disable paths also zero factor/units, matching what the scattered
 * clusters did: every glDisable(GL_POLYGON_OFFSET_FILL) in the engine was
 * paired with a glPolygonOffset(0,0) on the next line. */
void R_SetPolygonOffsetFill (qboolean enable, float factor, float units)
{
	int actions = h2_rs_offset (&rp, false, enable, factor, units);
	if (actions & 1)
		RP_Toggle (GL_POLYGON_OFFSET_FILL, rp.poly_offset_fill);
	if (actions & 2)
		RP_GL (glPolygonOffset_fp (rp.poly_factor, rp.poly_units));
}

void R_SetPolygonOffsetLine (qboolean enable, float factor, float units)
{
#ifdef USE_GLES
	/* The ES tier has no polygon offset for line rasterization -- unlike
	 * glBlendFunci above, which gl_func.h can stub, GL_POLYGON_OFFSET_LINE
	 * is not even an enum in <GLES3/gl3.h>, so this has to be compiled out
	 * rather than skipped at runtime.  Nothing calls this yet; it exists
	 * for the desktop wireframe paths. */
	(void) enable;
	(void) factor;
	(void) units;
#else
	int actions = h2_rs_offset (&rp, true, enable, factor, units);
	if (actions & 1)
		RP_Toggle (GL_POLYGON_OFFSET_LINE, rp.poly_offset_line);
	if (actions & 2)
		RP_GL (glPolygonOffset_fp (rp.poly_factor, rp.poly_units));
#endif	/* USE_GLES */
}

void R_SetPolygonMode (GLenum mode)
{
#ifdef USE_GLES
	/* No glPolygonMode on the ES tier, and the showtris pass returns
	 * early there anyway -- same shape as R_SetPolygonOffsetLine above,
	 * whose enum is not even in <GLES3/gl3.h>. */
	(void) mode;
#else
	if (h2_rs_polygon (&rp, mode))
		RP_GL (glPolygonMode_fp (GL_FRONT_AND_BACK, mode));
#endif	/* USE_GLES */
}

/* ------------------------------------------------------------------ */
/* Stencil                                                             */
/* ------------------------------------------------------------------ */

void R_SetStencilTest (qboolean enable)
{
	if (h2_rs_stencil (&rp, enable))
		RP_Toggle (GL_STENCIL_TEST, rp.stencil_test);
}

void R_SetStencilFunc (GLenum func, GLint ref, GLuint mask)
{
	if (h2_rs_stencil_func (&rp, func, ref, mask))
		RP_GL (glStencilFunc_fp (func, ref, mask));
}

void R_SetStencilOp (GLenum sfail, GLenum dpfail, GLenum dppass)
{
	if (h2_rs_stencil_op (&rp, sfail, dpfail, dppass))
		RP_GL (glStencilOp_fp (sfail, dpfail, dppass));
}

/* ------------------------------------------------------------------ */
/* Framebuffer writes                                                  */
/* ------------------------------------------------------------------ */

void R_SetColorMask (qboolean r, qboolean g, qboolean b, qboolean a)
{
	if (!h2_rs_color_mask (&rp, r, g, b, a))
		return;
	RP_GL (glColorMask_fp (r ? GL_TRUE : GL_FALSE, g ? GL_TRUE : GL_FALSE,
			b ? GL_TRUE : GL_FALSE, a ? GL_TRUE : GL_FALSE));
}

void R_SetAlphaToCoverage (qboolean enable)
{
	if (h2_rs_coverage (&rp, enable))
		RP_Toggle (GL_SAMPLE_ALPHA_TO_COVERAGE, rp.alpha_to_coverage);
}

/* ------------------------------------------------------------------ */
/* Point size, scissor, sample shading — unshadowed state              */
/* ------------------------------------------------------------------ */

/* Deliberately outside the shadow above: each is always set as a balanced
 * pair at the call site (point size 2.0 -> 1.0 around the square-particle
 * batch, scissor enable -> disable around the CSQC clip area and off ->
 * saved state around gl_shadow.c's passes, sample shading on -> off around
 * the 3D pass), so there is nothing for the shadow to deduplicate and no
 * state for a later draw to inherit unknowingly.  They live here, not at the
 * call sites, so no draw-state call sits outside this module: a second
 * backend (SDL_GPU, #447) needs one place that knows the whole draw state.
 * GitHub #453, #337. */
void GL_SetPointSize (float size)
{
	/* No glPointSize on the ES tier (gl_func.h stubs it): point size comes
	 * from the vertex shader's gl_PointSize output, so square-particle mode
	 * draws at 1px there.  The call is still spelled the same on both tiers. */
	RP_GL (glPointSize_fp (size));
}

void R_SetViewport (int x, int y, int width, int height)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_SetViewport (x, y, width, height);
		return;
	}
#endif
	glViewport_fp (x, y, width, height);
}

/* glGetIntegerv (GL_VIEWPORT): x, y, width, height (#340 P5a-1). */
void R_GetViewport (GLint vp[4])
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_GetViewport (vp);
		return;
	}
#endif
	glGetIntegerv_fp (GL_VIEWPORT, vp);
}

/* The values glClear writes, GL's defaults until set.  Not draw state, so
 * nothing is folded: every GL arm below is the bare call the call site used
 * to make.  Under -gpu they are what the next render pass clears to
 * (#340 P2b). */
static float	rp_clear_color[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
static double	rp_clear_depth = 1.0;
static GLint	rp_clear_stencil = 0;

void R_SetClearColor (float r, float g, float b, float a)
{
	rp_clear_color[0] = r;
	rp_clear_color[1] = g;
	rp_clear_color[2] = b;
	rp_clear_color[3] = a;
	RP_GL (glClearColor_fp (r, g, b, a));
}

void R_SetClearDepth (double depth)
{
	rp_clear_depth = depth;
	RP_GL (glClearDepth_fp (depth));
}

void R_SetClearStencil (GLint s)
{
	rp_clear_stencil = s;
	RP_GL (glClearStencil_fp (s));
}

void R_ClearBuffers (GLbitfield mask)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_Clear (mask, rp_clear_color, (float) rp_clear_depth, rp_clear_stencil);
		return;
	}
#endif
	glClear_fp (mask);
}

void GL_SetScissor (int x, int y, int width, int height)
{
	/* Coordinates are GL-native (origin bottom-left); the caller flips from
	 * Quake's top-left origin.  The SDL_GPU arm takes them unchanged: its
	 * render targets hold GL's rows in GL's order (VK_FLIP_Y, layout.inc). */
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_SetScissor (true, x, y, width, height);
		return;
	}
#endif
	glEnable_fp (GL_SCISSOR_TEST);
	glScissor_fp (x, y, width, height);
}

void GL_ResetScissor (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_SetScissor (false, 0, 0, 0, 0);
		return;
	}
#endif
	glDisable_fp (GL_SCISSOR_TEST);
}

qboolean R_GetScissor (GLint box[4])
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		return RG_GetScissor (box);
	}
#endif
	if (!glIsEnabled_fp (GL_SCISSOR_TEST))
		return false;
	glGetIntegerv_fp (GL_SCISSOR_BOX, box);
	return true;
}

/* frac <= 0 disables.  Desktop only -- the ES tier has no
 * glMinSampleShading, and the callers are compiled out there. */
void GL_SetSampleShading (float frac)
{
	int gpu = 0;
#ifdef USE_SDL_GPU
	gpu = R_GPU ();
#endif
	switch (h2_rs_sample_shading (frac, gpu, RP_DESKTOP))
	{
#ifdef USE_SDL_GPU
	case 2:
		RG_NoteUnhandled ("vid_fsaamode (SDL_GPU has no sample-rate shading)");
		break;
#endif
#ifndef USE_GLES
	case 1:
		RP_GL (glEnable_fp (GL_SAMPLE_SHADING));
		RP_GL (glMinSampleShading_fp (frac));
		break;
	case -1:
		RP_GL (glDisable_fp (GL_SAMPLE_SHADING));
		break;
#endif
	}
}

/* ------------------------------------------------------------------ */
/* Program                                                             */
/* ------------------------------------------------------------------ */

void R_UseProgram (GLuint program)
{
	if (h2_rs_program (&rp, program))
		RP_GL (glUseProgram_fp (program));
}

void R_PipelineForgetProgram (void)
{
	h2_rs_forget_program (&rp);
}

const rpipestate_t *R_PipelineState (void)
{
	return &rp;
}

/* ------------------------------------------------------------------ */
/* Bundles                                                             */
/* ------------------------------------------------------------------ */

void R_BindPipeline (const rpipeline_t *p)
{
	int bits = h2_rs_bind_pipeline (&rp, p, RP_DESKTOP);
	if (bits & (1 << 0)) RP_GL (glUseProgram_fp (rp.program));
	if (bits & (1 << 1)) RP_Toggle (GL_BLEND, rp.blend);
	if (bits & (1 << 2)) RP_GL (glBlendFunc_fp (p->blend_src, p->blend_dst));
	if (bits & (1 << 3)) RP_Toggle (GL_DEPTH_TEST, rp.depth_test);
	if (bits & (1 << 4)) RP_GL (glDepthMask_fp (rp.depth_mask ? GL_TRUE : GL_FALSE));
	if (bits & (1 << 5)) RP_GL (glDepthFunc_fp (rp.depth_func));
	if (bits & (1 << 6)) RP_GL (glCullFace_fp (rp.cull_face));
	if (bits & (1 << 7)) RP_Toggle (GL_CULL_FACE, rp.cull);
#ifndef USE_GLES
	if (bits & (1 << 8)) RP_GL (glPolygonMode_fp (GL_FRONT_AND_BACK, rp.polygon_mode));
#endif
	if (bits & (1 << 9)) RP_Toggle (GL_SAMPLE_ALPHA_TO_COVERAGE, rp.alpha_to_coverage);
}

/* ------------------------------------------------------------------ */
/* Context boundaries                                                  */
/* ------------------------------------------------------------------ */

void R_PipelineResetState (void)
{
	h2_rs_reset (&rp);

	RP_GL (glDisable_fp (GL_BLEND));
	RP_GL (glBlendFunc_fp (GL_ONE, GL_ZERO));
	RP_GL (glDisable_fp (GL_DEPTH_TEST));
	RP_GL (glDepthMask_fp (GL_TRUE));
	RP_GL (glDepthFunc_fp (GL_LESS));
	RP_GL (glDepthRange_fp (0.0, 1.0));
	RP_GL (glDisable_fp (GL_CULL_FACE));
	RP_GL (glCullFace_fp (GL_BACK));
	RP_GL (glPolygonMode_fp (GL_FRONT_AND_BACK, GL_FILL));
	RP_GL (glDisable_fp (GL_POLYGON_OFFSET_FILL));
	RP_GL (glPolygonOffset_fp (0.0f, 0.0f));
	RP_GL (glDisable_fp (GL_STENCIL_TEST));
	RP_GL (glStencilFunc_fp (GL_ALWAYS, 0, ~0u));
	RP_GL (glStencilOp_fp (GL_KEEP, GL_KEEP, GL_KEEP));
	RP_GL (glColorMask_fp (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE));
	RP_GL (glDisable_fp (GL_SAMPLE_ALPHA_TO_COVERAGE));
	RP_GL (glUseProgram_fp (0));
}
