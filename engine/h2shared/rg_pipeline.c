/* rg_pipeline.c -- SDL_GPU backend: graphics pipeline cache (#340 P1c)
 *
 * SDL_GPU bakes the draw state into an immutable pipeline object; the
 * engine sets it piece by piece through gl_pipeline.c, whose shadow
 * (R_PipelineState) is therefore the whole of it.  Each draw looks up the
 * pipeline for (shadow, program, primitive, vertex layout, target formats)
 * and creates it on first use.  Vertex layouts are interned here (#340 P2d):
 * the immediate batches' immvert_t is id 0, and each VAO shape an indexed
 * draw meets (rg_buffer.c) gets the next; the key holds the id.  SDL_GPU has no pipeline cache of its own; a
 * first-use hitch is acceptable for the 2D set, and pre-warming is decision 7
 * on #340.
 *
 * Mapping notes:
 *   - front face.  Every Vulkan vertex stage negates gl_Position.y
 *     (VK_FLIP_Y, layout.inc), and SDL_GPU's Vulkan backend draws with a
 *     negative-height viewport (y = top + h, height = -h) to give its NDC
 *     +y up.  Together they put a vertex at framebuffer row y_w, GL's window
 *     row, and Vulkan measures winding in framebuffer space with the
 *     opposite sign to GL's window space: GL's counter-clockwise front is
 *     SDL_GPU's clockwise.  GL's glFrontFace is never changed from GL_CCW in
 *     this engine.  tools/sweep-world-gpu.steps checks it with culling on
 *     (#340 P2b): gl_cull 1 must draw what gl_cull 0 draws.
 *   - GL_FRONT_AND_BACK culling draws nothing in GL and has no SDL_GPU mode,
 *     so it returns NULL and the draw is dropped, as GL drops it.
 *   - blend.  The effective funcs (blend_eff_*), never the shadow's
 *     RP_ENUM_UNKNOWN after R_SetBlend(true): that sentinel models a driver
 *     quirk for the redundancy filter, not the state a draw sees.
 *   - depth clip.  SDL_GPU clips to [0,1] NDC depth, which is GL's clip
 *     space under glClipControl(GL_ZERO_TO_ONE): -gpu runs the reversed-Z
 *     path (gl_clipcontrol_able, GL_Init_NullGL), so GL_Frustum emits [0,1]
 *     and the 3D view clips at the near and far planes as GL's does.  Clip
 *     follows the depth test (#340 P2b): a draw that tests depth is 3D and
 *     clips; one that does not -- the 2D canvas, GL_Ortho -99999..99999 --
 *     is clamped instead, which keeps its z inside whatever the projection.
 *     The few 3D draws made with the depth test off (r_showbboxes, the
 *     skeleton overlay, the pointfile, a mod's in-view menu panel) therefore
 *     clamp where GL clips: geometry nearer than the near plane or past the
 *     far plane is drawn.  The x/y planes still clip what is behind the eye.
 *   - stencil (#340 P2c).  glStencilFunc / glStencilOp set both faces, so
 *     one SDL_GPUStencilOpState serves front and back.  The reference is
 *     dynamic state (SDL_SetGPUStencilReference, rg_frame.c's replay), so a
 *     ref change costs no pipeline; func, ops and compare mask are keyed.
 *     GL_INCR / GL_DECR clamp and the _WRAP pair wraps, as in GL.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef USE_SDL_GPU
#error rg_pipeline.c is the SDL_GPU backend; CMake compiles it only with USE_SDL_GPU
#endif

#include "quakedef.h"
#include "rg_internal.h"
#include "rg_spirv.h"		/* the pre-warm list's fingerprint */
#include "gl_shader.h"		/* ATTR_* */

/* Everything a pipeline object is made from, zero-padded so the key can be
 * hashed and compared as bytes. */
typedef struct {
	GLuint		program;
	Uint32		prim, layout, depth_fmt;
	/* The colour targets, each with its own blend funcs (#340 P6c: WBOIT's
	 * revealage blends ZERO, ONE_MINUS_SRC_COLOR beside accum's ONE, ONE);
	 * the slots past ncolor zero. */
	Uint32		ncolor, color_fmt[RG_MAX_COLOR];
	Uint32		blend, blend_src[RG_MAX_COLOR], blend_dst[RG_MAX_COLOR];
	Uint32		depth_test, depth_write, depth_func;
	Uint32		cull_face;		/* 0 = no culling */
	Uint32		fill;
	Uint32		color_mask;
	Uint32		poly_offset;
	float		poly_factor, poly_units;
	Uint32		stencil, stencil_func, stencil_mask, sfail, dpfail, dppass;
	/* the target's sample count (#340 P6d: a pipeline's must be its pass's)
	 * and alpha to coverage, which is keyed only where it acts */
	Uint32		samples, a2c;
} rgpipekey_t;

/* Interned vertex layouts; the id is the index. */
#define RG_MAX_LAYOUTS	64
static rgvlayout_t	rg_layouts[RG_MAX_LAYOUTS];
static int		rg_numlayouts;

Uint32 RG_LayoutIntern (const rgvlayout_t *layout)
{
	int	i;

	for (i = 0; i < rg_numlayouts; i++)
	{
		if (!memcmp (&rg_layouts[i], layout, sizeof(*layout)))
			return (Uint32) i;
	}
	/* Content decides how many VAO shapes there are: refuse one more (its
	 * draws find no pipeline and are dropped, counted) rather than quit. */
	if (rg_numlayouts == RG_MAX_LAYOUTS)
	{
		RG_NoteUnhandled ("more vertex layouts than rg_pipeline.c holds (draws dropped)");
		return (Uint32) RG_MAX_LAYOUTS;
	}
	rg_layouts[rg_numlayouts] = *layout;
	return (Uint32) rg_numlayouts++;
}

int RG_LayoutCount (void)
{
	return rg_numlayouts;
}

typedef struct rgpipe_s {
	struct rgpipe_s			*next;
	rgpipekey_t			key;
	SDL_GPUGraphicsPipeline		*pipe;
} rgpipe_t;

#define RG_PIPE_BUCKETS	256
static rgpipe_t		*rg_pipes[RG_PIPE_BUCKETS];
static int		rg_numpipes;
static qboolean		rg_points_unsized;	/* no gl_PointSize 2: D3D12, Vulkan without largePoints */

qboolean RG_PointsUnsized (void)
{
	return rg_points_unsized;
}

const char *RG_PointsModeName (void)
{
	if (rg_points_unsized)
		return !strcmp (RG_DriverName (), "vulkan") ? "quads (no largePoints)" : "quads (no point size)";
	return !strcmp (RG_DriverName (), "vulkan") ? "2 px points (largePoints)" : "2 px points";
}
/* the last lookup's key and entry (RG_PipelineFor's fast path); cleared by
 * RG_Pipeline_ForgetProgram when evicted and by RG_Pipeline_Shutdown */
static rgpipekey_t	rg_last_key;
static rgpipe_t		*rg_last_pipe;

/* Pipeline pre-warm (#340 decision 7).  SDL_GPU has no pipeline cache, so
 * every pipeline is compiled by the driver the first time a draw needs it:
 * a frame that meets a new state combination pays for it there, the first
 * turn through a map stutters, and a timedemo's first frames run far slower
 * than its last.  So every pipeline made on demand is written to
 * <userdir>/gpu_pipelines.txt, and the next run makes each one as soon as
 * its program exists (RG_Pipeline_Prewarm, from RG_ProgramCreate), at start-
 * up, before any frame wants it.
 *
 * A record is the key's bytes with the program's run-specific GL name
 * replaced by its rprog_id_t, and the vertex layout's bytes in place of its
 * interned index, both of which differ run to run; hex, one per line.  The
 * first line is a fingerprint of the embedded SPIR-V and of both structs'
 * sizes: another build's list is ignored and started again, never half-
 * read.  The list only grows by keys this run met that it did not hold, and
 * is capped.  -gpunoprewarm reads none of it (it still records), so the
 * cost it saves can be measured. */
#define RG_PREWARM_FILE		"gpu_pipelines.txt"
#define RG_PREWARM_VERSION	1
#define RG_PREWARM_MAX		1024	/* a run meets a few hundred; the scan is linear */

typedef struct {
	rgpipekey_t	key;		/* program: the rprog_id_t; layout: 0 */
	rgvlayout_t	layout;
} rgprewarm_t;

static rgprewarm_t	*rg_prewarm;
static int		rg_numprewarm;
static qboolean		rg_prewarm_on;		/* the list may be appended to */
static char		rg_prewarm_path[MAX_OSPATH];
static Uint32		rg_prewarm_print;	/* this build's fingerprint */
/* what pipelines cost, for renderer_status: made from the list, made on
 * demand (each one a frame's stall), and the time each kind took */
static int		rg_pipes_warm, rg_pipes_demand;
static Uint64		rg_pipes_warm_ns, rg_pipes_demand_ns, rg_pipes_worst_ns;

static void RG_PrewarmRecord (const rgpipekey_t *k, const rgprog_t *prog);

/* FNV-1a a word at a time: the key is all 32-bit fields (its size is a
 * multiple of 4, checked below), and a byte loop over it was a measurable
 * share of every draw (#340 per-draw cost). */
static Uint32 RG_KeyHash (const rgpipekey_t *k)
{
	Uint32		w[sizeof(*k) / 4];
	Uint32		h = 2166136261u;
	size_t		i;

	memcpy (w, k, sizeof(w));
	for (i = 0; i < sizeof(w) / 4; i++)
		h = (h ^ w[i]) * 16777619u;
	return h ^ (h >> 15);
}
typedef char rg_pipekey_words[(sizeof(rgpipekey_t) % 4 == 0) ? 1 : -1];

static SDL_GPUBlendFactor RG_BlendFactor (GLenum f)
{
	switch (f)
	{
	case GL_ZERO:			return SDL_GPU_BLENDFACTOR_ZERO;
	case GL_ONE:			return SDL_GPU_BLENDFACTOR_ONE;
	case GL_SRC_COLOR:		return SDL_GPU_BLENDFACTOR_SRC_COLOR;
	case GL_ONE_MINUS_SRC_COLOR:	return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
	case GL_DST_COLOR:		return SDL_GPU_BLENDFACTOR_DST_COLOR;
	case GL_ONE_MINUS_DST_COLOR:	return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
	case GL_SRC_ALPHA:		return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
	case GL_ONE_MINUS_SRC_ALPHA:	return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	case GL_DST_ALPHA:		return SDL_GPU_BLENDFACTOR_DST_ALPHA;
	case GL_ONE_MINUS_DST_ALPHA:	return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
	case GL_CONSTANT_COLOR:		return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
	case GL_ONE_MINUS_CONSTANT_COLOR: return SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
	case GL_SRC_ALPHA_SATURATE:	return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
	}
	return SDL_GPU_BLENDFACTOR_INVALID;
}

static SDL_GPUCompareOp RG_CompareOp (GLenum f)
{
	switch (f)
	{
	case GL_NEVER:		return SDL_GPU_COMPAREOP_NEVER;
	case GL_LESS:		return SDL_GPU_COMPAREOP_LESS;
	case GL_EQUAL:		return SDL_GPU_COMPAREOP_EQUAL;
	case GL_LEQUAL:		return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
	case GL_GREATER:	return SDL_GPU_COMPAREOP_GREATER;
	case GL_NOTEQUAL:	return SDL_GPU_COMPAREOP_NOT_EQUAL;
	case GL_GEQUAL:		return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
	case GL_ALWAYS:		return SDL_GPU_COMPAREOP_ALWAYS;
	}
	return SDL_GPU_COMPAREOP_INVALID;
}

static SDL_GPUStencilOp RG_StencilOp (GLenum op)
{
	switch (op)
	{
	case GL_KEEP:		return SDL_GPU_STENCILOP_KEEP;
	case GL_ZERO:		return SDL_GPU_STENCILOP_ZERO;
	case GL_REPLACE:	return SDL_GPU_STENCILOP_REPLACE;
	case GL_INCR:		return SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP;
	case GL_DECR:		return SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP;
	case GL_INVERT:		return SDL_GPU_STENCILOP_INVERT;
	case GL_INCR_WRAP:	return SDL_GPU_STENCILOP_INCREMENT_AND_WRAP;
	case GL_DECR_WRAP:	return SDL_GPU_STENCILOP_DECREMENT_AND_WRAP;
	}
	return SDL_GPU_STENCILOP_INVALID;
}

/* The key for the current state; false for a state SDL_GPU cannot draw. */
static qboolean RG_MakeKey (rgpipekey_t *k, const rgprog_t *prog, SDL_GPUPrimitiveType prim,
			    Uint32 layout, const rgtarget_t *tgt)
{
	const rpipestate_t	*s = R_PipelineState ();
	SDL_GPUTextureFormat	depth = tgt->dfmt;
	int			i;

	memset (k, 0, sizeof(*k));
	k->program = prog->name;
	k->prim = prim;
	k->layout = layout;
	k->ncolor = (Uint32) q_max (q_min (tgt->ncolor, RG_MAX_COLOR), 0);
	for (i = 0; i < (int) k->ncolor; i++)
		k->color_fmt[i] = tgt->cfmt[i];
	k->depth_fmt = depth;
	k->samples = (Uint32) q_max (tgt->samples, 1);
	/* GL_SAMPLE_ALPHA_TO_COVERAGE does nothing on a single-sample target,
	 * nor on one with no colour to take the alpha from: keyed off there,
	 * so r_alphatocoverage 1 at -fsaa 0 shares every pipeline. */
	k->a2c = (s->alpha_to_coverage && k->samples > 1 && k->ncolor) ? 1 : 0;
	if (s->blend && k->ncolor)
	{
		k->blend = 1;
		/* Draw buffer i blends with glBlendFunci (i)'s funcs.  The shadow
		 * holds the first RP_MAX_BLEND_TARGETS (2, all OIT uses); a buffer
		 * past them takes the last one's, which is GL's only after
		 * glBlendFunc, so nothing may draw into more until the shadow
		 * grows to RG_MAX_COLOR. */
		for (i = 0; i < (int) k->ncolor; i++)
		{
			int	b = q_min (i, RP_MAX_BLEND_TARGETS - 1);

			k->blend_src[i] = s->blend_eff_src[b];
			k->blend_dst[i] = s->blend_eff_dst[b];
		}
	}
	k->depth_test = s->depth_test;
	k->depth_write = s->depth_mask;
	k->depth_func = (s->depth_func == RP_ENUM_UNKNOWN) ? GL_LESS : s->depth_func;
	/* GL runs no depth test on a target without depth: it passes and writes
	 * nothing (the bloom pyramid's colour-only targets, #340 P4e). */
	if (depth == SDL_GPU_TEXTUREFORMAT_INVALID)
	{
		k->depth_test = k->depth_write = 0;
		k->depth_func = GL_LESS;
	}
	if (s->cull)
	{
		if (s->cull_face == GL_FRONT_AND_BACK)
			return false;
		k->cull_face = (s->cull_face == GL_FRONT) ? GL_FRONT : GL_BACK;
	}
	k->fill = (s->polygon_mode == GL_LINE) ? 1 : 0;
	if (s->polygon_mode == GL_POINT)
	{
		RG_NoteUnhandled ("glPolygonMode GL_POINT (drawn filled)");
		k->fill = 0;
	}
	k->color_mask = (s->color_mask[0] ? 1 : 0) | (s->color_mask[1] ? 2 : 0) |
			(s->color_mask[2] ? 4 : 0) | (s->color_mask[3] ? 8 : 0);
	/* Blending and the colour mask act on a colour target alone: a
	 * depth-only pass (#340 P6b) keys neither, so whatever the 3D view
	 * left them at, its faces share one pipeline (blend is left 0 above). */
	if (!k->ncolor)
		k->color_mask = 0;
	if (s->poly_offset_fill || (s->poly_offset_line && k->fill))
	{
		k->poly_offset = 1;
		k->poly_factor = s->poly_factor;
		k->poly_units = s->poly_units;
	}
	/* GL runs the stencil test only where there is a stencil buffer: on a
	 * target without one it passes and writes nothing, so it is left out. */
	if (s->stencil_test && RG_FormatHasStencil (depth))
	{
		if (RG_CompareOp (s->stencil_func) == SDL_GPU_COMPAREOP_INVALID ||
		    RG_StencilOp (s->stencil_sfail) == SDL_GPU_STENCILOP_INVALID ||
		    RG_StencilOp (s->stencil_dpfail) == SDL_GPU_STENCILOP_INVALID ||
		    RG_StencilOp (s->stencil_dppass) == SDL_GPU_STENCILOP_INVALID)
		{
			RG_NoteUnhandled ("stencil func or op with no SDL_GPU equivalent");
			return false;
		}
		k->stencil = 1;
		k->stencil_func = s->stencil_func;
		k->stencil_mask = s->stencil_mask & 0xFF;
		k->sfail = s->stencil_sfail;
		k->dpfail = s->stencil_dpfail;
		k->dppass = s->stencil_dppass;
	}
	return true;
}

static SDL_GPUGraphicsPipeline *RG_CreatePipeline (const rgpipekey_t *k, const rgprog_t *prog)
{
	SDL_GPUGraphicsPipelineCreateInfo	ci;
	SDL_GPUColorTargetDescription		ct[RG_MAX_COLOR];
	SDL_GPUColorComponentFlags		mask;
	SDL_GPUVertexBufferDescription		vb[RG_MAX_VBUFS];
	SDL_GPUVertexAttribute			va[RG_MAX_VATTRS];
	const rgvlayout_t			*l = &rg_layouts[k->layout];
	SDL_GPUGraphicsPipeline			*pipe;
	Uint32					i;

	SDL_zero (ci);
	SDL_zero (ct);
	SDL_zero (vb);
	SDL_zero (va);
	ci.vertex_shader = prog->vs;
	ci.fragment_shader = prog->fs;

	/* The vertex input is the key's interned layout, exactly. */
	for (i = 0; i < l->num_slots; i++)
	{
		vb[i].slot = i;
		vb[i].pitch = l->slot[i].pitch;
		vb[i].input_rate = l->slot[i].instance ? SDL_GPU_VERTEXINPUTRATE_INSTANCE
						       : SDL_GPU_VERTEXINPUTRATE_VERTEX;
	}
	for (i = 0; i < l->num_attrs; i++)
	{
		va[i].location = l->attr[i].location;
		va[i].buffer_slot = l->attr[i].slot;
		va[i].format = (SDL_GPUVertexElementFormat) l->attr[i].format;
		va[i].offset = l->attr[i].offset;
	}
	ci.vertex_input_state.vertex_buffer_descriptions = vb;
	ci.vertex_input_state.num_vertex_buffers = l->num_slots;
	ci.vertex_input_state.vertex_attributes = va;
	ci.vertex_input_state.num_vertex_attributes = l->num_attrs;

	ci.primitive_type = (SDL_GPUPrimitiveType) k->prim;

	ci.rasterizer_state.fill_mode = k->fill ? SDL_GPU_FILLMODE_LINE : SDL_GPU_FILLMODE_FILL;
	ci.rasterizer_state.cull_mode = (k->cull_face == GL_FRONT) ? SDL_GPU_CULLMODE_FRONT :
					(k->cull_face == GL_BACK) ? SDL_GPU_CULLMODE_BACK :
					SDL_GPU_CULLMODE_NONE;
	ci.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;	/* GL_CCW, Y-flipped */
	if (k->poly_offset)
	{
		ci.rasterizer_state.enable_depth_bias = true;
		ci.rasterizer_state.depth_bias_constant_factor = k->poly_units;
		ci.rasterizer_state.depth_bias_slope_factor = k->poly_factor;
	}
	ci.rasterizer_state.enable_depth_clip = k->depth_test ? true : false;

	ci.multisample_state.sample_count = RG_SampleCount ((int) k->samples);
	ci.multisample_state.enable_alpha_to_coverage = k->a2c ? true : false;

	ci.depth_stencil_state.enable_depth_test = k->depth_test ? true : false;
	ci.depth_stencil_state.enable_depth_write = (k->depth_test && k->depth_write) ? true : false;
	ci.depth_stencil_state.compare_op = k->depth_test ? RG_CompareOp (k->depth_func)
							  : SDL_GPU_COMPAREOP_ALWAYS;
	if (k->stencil)
	{
		SDL_GPUStencilOpState	st;

		st.compare_op = RG_CompareOp (k->stencil_func);
		st.fail_op = RG_StencilOp (k->sfail);
		st.depth_fail_op = RG_StencilOp (k->dpfail);
		st.pass_op = RG_StencilOp (k->dppass);
		ci.depth_stencil_state.front_stencil_state = st;
		ci.depth_stencil_state.back_stencil_state = st;
		ci.depth_stencil_state.enable_stencil_test = true;
		ci.depth_stencil_state.compare_mask = (Uint8) k->stencil_mask;
		/* glStencilMask's default; the engine never changes it. */
		ci.depth_stencil_state.write_mask = 0xFF;
	}

	/* glColorMask, unindexed, masks every draw buffer alike. */
	mask = (SDL_GPUColorComponentFlags)
		(((k->color_mask & 1) ? SDL_GPU_COLORCOMPONENT_R : 0) |
		 ((k->color_mask & 2) ? SDL_GPU_COLORCOMPONENT_G : 0) |
		 ((k->color_mask & 4) ? SDL_GPU_COLORCOMPONENT_B : 0) |
		 ((k->color_mask & 8) ? SDL_GPU_COLORCOMPONENT_A : 0));
	for (i = 0; i < k->ncolor; i++)
	{
		ct[i].format = (SDL_GPUTextureFormat) k->color_fmt[i];
		if (k->blend)
		{
			SDL_GPUBlendFactor	src = RG_BlendFactor (k->blend_src[i]);
			SDL_GPUBlendFactor	dst = RG_BlendFactor (k->blend_dst[i]);

			if (src == SDL_GPU_BLENDFACTOR_INVALID || dst == SDL_GPU_BLENDFACTOR_INVALID)
			{
				RG_NoteUnhandled ("blend factor with no SDL_GPU equivalent");
				return NULL;
			}
			ct[i].blend_state.enable_blend = true;
			ct[i].blend_state.src_color_blendfactor = ct[i].blend_state.src_alpha_blendfactor = src;
			ct[i].blend_state.dst_color_blendfactor = ct[i].blend_state.dst_alpha_blendfactor = dst;
			ct[i].blend_state.color_blend_op = ct[i].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		}
		ct[i].blend_state.enable_color_write_mask = true;
		ct[i].blend_state.color_write_mask = mask;
	}
	/* A depth-only target (the shadow maps, #340 P6b) has no colour
	 * target to describe: num_color_targets 0, as SDL refuses a colour
	 * target with no format. */
	if (k->ncolor)
	{
		ci.target_info.color_target_descriptions = ct;
		ci.target_info.num_color_targets = k->ncolor;
	}
	if (k->depth_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
	{
		ci.target_info.has_depth_stencil_target = true;
		ci.target_info.depth_stencil_format = (SDL_GPUTextureFormat) k->depth_fmt;
	}

	pipe = SDL_CreateGPUGraphicsPipeline (rg_dev, &ci);
	if (!pipe)
		Con_Printf ("SDL_GPU: pipeline for program %s failed (%s)\n",
			    R_Program_Name (prog->id), SDL_GetError ());
	return pipe;
}

SDL_GPUGraphicsPipeline *RG_PipelineFor (const rgprog_t *prog, SDL_GPUPrimitiveType prim,
					 Uint32 layout, const rgtarget_t *tgt)
{
	rgpipekey_t	k;
	rgpipe_t	*p;
	Uint32		b;

	if (!prog || prog->compute || layout >= (Uint32) rg_numlayouts)
		return NULL;
	/* D3D12 has no point size (SPIRV-Cross drops gl_PointSize from the
	 * DXIL, so a point is one pixel), and Vulkan without largePoints has
	 * only size 1 in spec.  gl_particles 0 draws its squares as quads on
	 * both (RG_PointsUnsized, r_part.c); any point that still reaches here
	 * is counted, so renderer_status says so (#340 P7b). */
	if (prim == SDL_GPU_PRIMITIVETYPE_POINTLIST && rg_points_unsized)
		RG_NoteUnhandled ("point drawn on a device with no point size (D3D12, or Vulkan without largePoints)");
	if (!RG_MakeKey (&k, prog, prim, layout, tgt))
		return NULL;
	/* Runs of draws share one state -- a world texture chain, the 2D, a
	 * brush model's faces -- so the last key answers most lookups with one
	 * compare and no hash (#340 per-draw cost). */
	if (rg_last_pipe && !memcmp (&rg_last_key, &k, sizeof(k)))
		return rg_last_pipe->pipe;
	b = RG_KeyHash (&k) & (RG_PIPE_BUCKETS - 1);
	for (p = rg_pipes[b]; p; p = p->next)
	{
		if (!memcmp (&p->key, &k, sizeof(k)))
		{
			rg_last_key = k;
			rg_last_pipe = p;
			return p->pipe;
		}
	}
	p = (rgpipe_t *) malloc (sizeof(rgpipe_t));
	if (!p)
		Sys_Error ("SDL_GPU: out of memory for pipelines");
	p->key = k;
	/* A failure is cached too (NULL), so it is reported once, not per draw. */
	{
		Uint64	t0 = SDL_GetTicksNS (), dt;

		p->pipe = RG_CreatePipeline (&k, prog);
		dt = SDL_GetTicksNS () - t0;
		rg_pipes_demand++;
		rg_pipes_demand_ns += dt;
		if (dt > rg_pipes_worst_ns)
			rg_pipes_worst_ns = dt;
	}
	p->next = rg_pipes[b];
	rg_pipes[b] = p;
	rg_numpipes++;
	rg_last_key = k;
	rg_last_pipe = p;
	if (p->pipe)
		RG_PrewarmRecord (&k, prog);
	return p->pipe;
}

/* ------------------------------------------------------------------ */
/* Pre-warm (#340 decision 7)                                          */
/* ------------------------------------------------------------------ */

static Uint32 RG_PrewarmFingerprint (void)
{
	Uint32	h = 2166136261u;
	int	i;
	size_t	j;

#define RG_FNV(byte)	(h = (h ^ (Uint8) (byte)) * 16777619u)
	RG_FNV (RG_PREWARM_VERSION);
	RG_FNV (sizeof(rgpipekey_t));
	RG_FNV (sizeof(rgpipekey_t) >> 8);
	RG_FNV (sizeof(rgvlayout_t));
	RG_FNV (sizeof(rgvlayout_t) >> 8);
	for (i = 0; i < rg_spirv_count; i++)
	{
		const Uint8	*b = (const Uint8 *) rg_spirv[i].code;

		for (j = 0; rg_spirv[i].name[j]; j++)
			RG_FNV (rg_spirv[i].name[j]);
		for (j = 0; j < rg_spirv[i].size; j++)
			RG_FNV (b[j]);
	}
#undef RG_FNV
	return h;
}

static void RG_HexOut (FILE *f, const void *data, size_t n)
{
	const Uint8	*b = (const Uint8 *) data;
	size_t		i;

	for (i = 0; i < n; i++)
		fprintf (f, "%02x", b[i]);
}

/* `n` bytes of hex from *s into out; false on anything else. */
static qboolean RG_HexIn (const char **s, void *out, size_t n)
{
	Uint8	*b = (Uint8 *) out;
	size_t	i;
	int	k, v;

	for (i = 0; i < n; i++)
	{
		v = 0;
		for (k = 0; k < 2; k++)
		{
			char	c = *(*s)++;

			v <<= 4;
			if (c >= '0' && c <= '9')
				v |= c - '0';
			else if (c >= 'a' && c <= 'f')
				v |= c - 'a' + 10;
			else
				return false;
		}
		b[i] = (Uint8) v;
	}
	return true;
}

static qboolean RG_PrewarmHave (const rgprewarm_t *r)
{
	int	i;

	for (i = 0; i < rg_numprewarm; i++)
	{
		if (!memcmp (&rg_prewarm[i], r, sizeof(*r)))
			return true;
	}
	return false;
}

static void RG_PrewarmAdd (const rgprewarm_t *r)
{
	if (rg_numprewarm == RG_PREWARM_MAX)
		return;
	if (!rg_prewarm)
		rg_prewarm = (rgprewarm_t *) malloc (RG_PREWARM_MAX * sizeof(rgprewarm_t));
	if (!rg_prewarm)
		return;
	rg_prewarm[rg_numprewarm++] = *r;
}

/* Read the list, or start it again for this build.  The list is loaded
 * even under -gpunoprewarm, so what this run meets is still recorded only
 * once. */
static void RG_PrewarmLoad (void)
{
	FILE		*f;
	char		line[2 * (sizeof(rgprewarm_t) + 8) + 64];
	unsigned int	ver = 0, print = 0;
	qboolean	ok = false;

	rg_numprewarm = 0;
	rg_prewarm_on = false;
	rg_prewarm_print = RG_PrewarmFingerprint ();
	FS_MakePath_BUF (FS_USERDIR, NULL, rg_prewarm_path, sizeof(rg_prewarm_path), RG_PREWARM_FILE);
	f = Sys_fopen (rg_prewarm_path, "r");
	if (f)
	{
		if (fgets (line, sizeof(line), f) &&
		    sscanf (line, "hexenwail-gpu-pipelines %u %x", &ver, &print) == 2 &&
		    ver == RG_PREWARM_VERSION && print == rg_prewarm_print)
			ok = true;
		while (ok && fgets (line, sizeof(line), f))
		{
			rgprewarm_t	r;
			const char	*s = line;

			memset (&r, 0, sizeof(r));
			/* a torn last line (a crash mid-append) is skipped, not fatal */
			if (!RG_HexIn (&s, &r.key, sizeof(r.key)) || *s++ != ' ' ||
			    !RG_HexIn (&s, &r.layout, sizeof(r.layout)))
				continue;
			if (!RG_PrewarmHave (&r))
				RG_PrewarmAdd (&r);
		}
		fclose (f);
	}
	if (!ok)
	{
		/* missing, unreadable, or another build's: this build's, empty */
		f = Sys_fopen (rg_prewarm_path, "w");
		if (!f)
			return;
		fprintf (f, "hexenwail-gpu-pipelines %u %08x\n", RG_PREWARM_VERSION, rg_prewarm_print);
		fclose (f);
		rg_numprewarm = 0;
	}
	rg_prewarm_on = true;
}

/* A pipeline made on demand: add it to the list unless the list has it. */
static void RG_PrewarmRecord (const rgpipekey_t *k, const rgprog_t *prog)
{
	rgprewarm_t	r;
	FILE		*f;

	if (!rg_prewarm_on || k->layout >= (Uint32) rg_numlayouts || rg_numprewarm == RG_PREWARM_MAX)
		return;
	memset (&r, 0, sizeof(r));
	r.key = *k;
	r.key.program = (GLuint) prog->id;
	r.key.layout = 0;
	r.layout = rg_layouts[k->layout];
	if (RG_PrewarmHave (&r))
		return;
	RG_PrewarmAdd (&r);
	f = Sys_fopen (rg_prewarm_path, "a");
	if (!f)
		return;
	RG_HexOut (f, &r.key, sizeof(r.key));
	fputc (' ', f);
	RG_HexOut (f, &r.layout, sizeof(r.layout));
	fputc ('\n', f);
	fclose (f);
}

void RG_Pipeline_Prewarm (const rgprog_t *prog)
{
	int	i;

	if (!prog || prog->compute || !rg_numprewarm || COM_CheckParm ("-gpunoprewarm"))
		return;
	for (i = 0; i < rg_numprewarm; i++)
	{
		const rgprewarm_t	*r = &rg_prewarm[i];
		rgpipekey_t		k;
		rgpipe_t		*p;
		Uint32			b, layout;
		Uint64			t0;

		if (r->key.program != (GLuint) prog->id)
			continue;
		layout = RG_LayoutIntern (&r->layout);
		if (layout >= (Uint32) rg_numlayouts)
			continue;
		k = r->key;
		k.program = prog->name;
		k.layout = layout;
		b = RG_KeyHash (&k) & (RG_PIPE_BUCKETS - 1);
		for (p = rg_pipes[b]; p; p = p->next)
		{
			if (!memcmp (&p->key, &k, sizeof(k)))
				break;
		}
		if (p)
			continue;
		p = (rgpipe_t *) malloc (sizeof(rgpipe_t));
		if (!p)
			Sys_Error ("SDL_GPU: out of memory for pipelines");
		p->key = k;
		t0 = SDL_GetTicksNS ();
		p->pipe = RG_CreatePipeline (&k, prog);
		rg_pipes_warm_ns += SDL_GetTicksNS () - t0;
		rg_pipes_warm++;
		p->next = rg_pipes[b];
		rg_pipes[b] = p;
		rg_numpipes++;
	}
}

void RG_Pipeline_Status (void)
{
	Con_Printf ("[RENDERER] SDL_GPU pipelines: %d (%d from the pre-warm list in %.1f ms, %d made on first use "
		    "in %.1f ms, worst %.1f ms; list %d keys%s)\n",
		    rg_numpipes, rg_pipes_warm, rg_pipes_warm_ns / 1e6, rg_pipes_demand,
		    rg_pipes_demand_ns / 1e6, rg_pipes_worst_ns / 1e6, rg_numprewarm,
		    COM_CheckParm ("-gpunoprewarm") ? ", not read (-gpunoprewarm)" : "");
}

int RG_PipelineCount (void)
{
	return rg_numpipes;
}

void RG_Pipeline_ForgetProgram (GLuint program)
{
	int		i;
	rgpipe_t	**pp, *p;

	if (program == 0)
		return;
	for (i = 0; i < RG_PIPE_BUCKETS; i++)
	{
		pp = &rg_pipes[i];
		while ((p = *pp) != NULL)
		{
			if (p->key.program == program)
			{
				*pp = p->next;
				if (rg_last_pipe == p)
					rg_last_pipe = NULL;
				if (p->pipe && rg_dev)
					SDL_ReleaseGPUGraphicsPipeline (rg_dev, p->pipe);
				free (p);
				rg_numpipes--;
			}
			else
				pp = &p->next;
		}
	}
}

void RG_Pipeline_Init (void)
{
	rgvlayout_t	imm;

	memset (rg_pipes, 0, sizeof(rg_pipes));
	rg_numpipes = 0;
	rg_last_pipe = NULL;
	rg_points_unsized = !strcmp (RG_DriverName (), "direct3d12") ||
		(!strcmp (RG_DriverName (), "vulkan") && !RG_VulkanLargePoints ());
	rg_pipes_warm = rg_pipes_demand = 0;
	rg_pipes_warm_ns = rg_pipes_demand_ns = rg_pipes_worst_ns = 0;

	/* RG_VL_IMM: immvert_t.  Every attribute is supplied whether or not the
	 * stage reads it, as the GL VAO enables all four. */
	rg_numlayouts = 0;
	memset (&imm, 0, sizeof(imm));
	imm.num_slots = 1;
	imm.slot[0].pitch = 11 * sizeof(float);
	imm.num_attrs = 4;
	imm.attr[0].location = ATTR_POSITION;
	imm.attr[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
	imm.attr[0].offset = 0;
	imm.attr[1].location = ATTR_TEXCOORD;
	imm.attr[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
	imm.attr[1].offset = 3 * sizeof(float);
	imm.attr[2].location = ATTR_LMCOORD;
	imm.attr[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
	imm.attr[2].offset = 5 * sizeof(float);
	imm.attr[3].location = ATTR_COLOR;
	imm.attr[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
	imm.attr[3].offset = 7 * sizeof(float);
	if (RG_LayoutIntern (&imm) != RG_VL_IMM)
		Sys_Error ("SDL_GPU: the immediate layout is not layout %u", RG_VL_IMM);
	memset (&imm, 0, sizeof(imm));
	if (RG_LayoutIntern (&imm) != RG_VL_NONE)
		Sys_Error ("SDL_GPU: the empty layout is not layout %u", RG_VL_NONE);
	/* after the two fixed layouts: a record's layout is interned on top */
	RG_PrewarmLoad ();
}

void RG_Pipeline_Shutdown (void)
{
	int		i;
	rgpipe_t	*p, *next;

	for (i = 0; i < RG_PIPE_BUCKETS; i++)
	{
		for (p = rg_pipes[i]; p; p = next)
		{
			next = p->next;
			if (p->pipe && rg_dev)
				SDL_ReleaseGPUGraphicsPipeline (rg_dev, p->pipe);
			free (p);
		}
		rg_pipes[i] = NULL;
	}
	rg_numpipes = 0;
	rg_last_pipe = NULL;
	rg_numlayouts = 0;
	free (rg_prewarm);
	rg_prewarm = NULL;
	rg_numprewarm = 0;
	rg_prewarm_on = false;
}
