/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen pre-port renderer excerpts for the differential only.
 * Copyright (C) 2026  Contributors of the uHexen2 project
 */
/* gl_pipeline.c */
#ifdef USE_SDL_GPU
#define RP_GL(call)	do { if (!R_GPU ()) { call; } } while (0)
#else
#define RP_GL(call)	do { call; } while (0)
#endif

#ifdef USE_GLES
#define RP_HAS_BLEND_FUNCI	0
#else
#define RP_HAS_BLEND_FUNCI	(glBlendFunci_fp != NULL)
#endif

static rpipestate_t rp = {
	false,
	{ GL_ONE, GL_ONE },
	{ GL_ZERO, GL_ZERO },
	{ GL_ONE, GL_ONE },
	{ GL_ZERO, GL_ZERO },
	false,
	true,
	GL_LESS,
	0.0, 1.0,
	false,
	GL_BACK,
	GL_FILL,
	false, false,
	0.0f, 0.0f,
	false,
	GL_ALWAYS, 0, ~0u,
	GL_KEEP, GL_KEEP, GL_KEEP,
	{ true, true, true, true },
	false,
	0,
	true
};

void R_SetBlend (qboolean enable)
{
	if (rp.blend == !!enable)
		return;
	rp.blend = enable ? true : false;
	if (rp.blend)
	{
		RP_GL (glEnable_fp (GL_BLEND));

		rp.blend_src[0] = rp.blend_dst[0] = RP_ENUM_UNKNOWN;
		rp.blend_src[1] = rp.blend_dst[1] = RP_ENUM_UNKNOWN;
	}
	else
	{
		RP_GL (glDisable_fp (GL_BLEND));
	}
}

void R_SetBlendFunc (GLenum src, GLenum dst)
{
	int i;

	if (rp.blend_src[0] == src && rp.blend_dst[0] == dst &&
	    rp.blend_src[1] == src && rp.blend_dst[1] == dst)
		return;

	RP_GL (glBlendFunc_fp (src, dst));

	for (i = 0; i < RP_MAX_BLEND_TARGETS; i++)
	{
		rp.blend_src[i] = rp.blend_eff_src[i] = src;
		rp.blend_dst[i] = rp.blend_eff_dst[i] = dst;
	}
}

void R_SetBlendFuncIndexed (GLuint buf, GLenum src, GLenum dst)
{
	if (!RP_HAS_BLEND_FUNCI)
		return;
	if (buf < RP_MAX_BLEND_TARGETS &&
	    rp.blend_src[buf] == src && rp.blend_dst[buf] == dst)
		return;

	RP_GL (glBlendFunci_fp (buf, src, dst));
	if (buf < RP_MAX_BLEND_TARGETS)
	{
		rp.blend_src[buf] = rp.blend_eff_src[buf] = src;
		rp.blend_dst[buf] = rp.blend_eff_dst[buf] = dst;
	}
}

void R_SetDepthTest (qboolean enable)
{
	if (rp.depth_test == !!enable)
		return;
	rp.depth_test = enable ? true : false;
	if (rp.depth_test)
		RP_GL (glEnable_fp (GL_DEPTH_TEST));
	else
		RP_GL (glDisable_fp (GL_DEPTH_TEST));
}

void R_SetDepthMask (qboolean enable)
{
	if (rp.depth_mask == !!enable)
		return;
	rp.depth_mask = enable ? true : false;
	RP_GL (glDepthMask_fp (rp.depth_mask ? GL_TRUE : GL_FALSE));
}

void R_SetDepthFunc (GLenum func)
{
	if (rp.depth_func == func)
		return;
	rp.depth_func = func;
	RP_GL (glDepthFunc_fp (func));
}

void R_SetDepthRange (double znear, double zfar)
{
	if (rp.depth_near == znear && rp.depth_far == zfar)
		return;
	rp.depth_near = znear;
	rp.depth_far = zfar;
	RP_GL (glDepthRange_fp (znear, zfar));
}

void R_SetCull (qboolean enable)
{
	if (rp.cull == !!enable)
		return;
	rp.cull = enable ? true : false;
	if (rp.cull)
		RP_GL (glEnable_fp (GL_CULL_FACE));
	else
		RP_GL (glDisable_fp (GL_CULL_FACE));
}

void R_SetCullFace (GLenum face)
{
	if (rp.cull_face == face)
		return;
	rp.cull_face = face;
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

void R_SetPolygonOffsetFill (qboolean enable, float factor, float units)
{
	if (!enable)
	{
		factor = 0.0f;
		units = 0.0f;
	}

	if (rp.poly_offset_fill != !!enable)
	{
		rp.poly_offset_fill = enable ? true : false;
		if (rp.poly_offset_fill)
			RP_GL (glEnable_fp (GL_POLYGON_OFFSET_FILL));
		else
			RP_GL (glDisable_fp (GL_POLYGON_OFFSET_FILL));
	}
	if (rp.poly_factor != factor || rp.poly_units != units)
	{
		rp.poly_factor = factor;
		rp.poly_units = units;
		RP_GL (glPolygonOffset_fp (factor, units));
	}
}

void R_SetPolygonOffsetLine (qboolean enable, float factor, float units)
{
#ifdef USE_GLES

	(void) enable;
	(void) factor;
	(void) units;
#else
	if (!enable)
	{
		factor = 0.0f;
		units = 0.0f;
	}

	if (rp.poly_offset_line != !!enable)
	{
		rp.poly_offset_line = enable ? true : false;
		if (rp.poly_offset_line)
			RP_GL (glEnable_fp (GL_POLYGON_OFFSET_LINE));
		else
			RP_GL (glDisable_fp (GL_POLYGON_OFFSET_LINE));
	}
	if (rp.poly_factor != factor || rp.poly_units != units)
	{
		rp.poly_factor = factor;
		rp.poly_units = units;
		RP_GL (glPolygonOffset_fp (factor, units));
	}
#endif
}

void R_SetPolygonMode (GLenum mode)
{
#ifdef USE_GLES

	(void) mode;
#else
	if (rp.polygon_mode == mode)
		return;
	rp.polygon_mode = mode;
	RP_GL (glPolygonMode_fp (GL_FRONT_AND_BACK, mode));
#endif
}

void R_SetStencilTest (qboolean enable)
{
	if (rp.stencil_test == !!enable)
		return;
	rp.stencil_test = enable ? true : false;
	if (rp.stencil_test)
		RP_GL (glEnable_fp (GL_STENCIL_TEST));
	else
		RP_GL (glDisable_fp (GL_STENCIL_TEST));
}

void R_SetStencilFunc (GLenum func, GLint ref, GLuint mask)
{
	if (rp.stencil_func == func && rp.stencil_ref == ref &&
	    rp.stencil_mask == mask)
		return;
	rp.stencil_func = func;
	rp.stencil_ref = ref;
	rp.stencil_mask = mask;
	RP_GL (glStencilFunc_fp (func, ref, mask));
}

void R_SetStencilOp (GLenum sfail, GLenum dpfail, GLenum dppass)
{
	if (rp.stencil_sfail == sfail && rp.stencil_dpfail == dpfail &&
	    rp.stencil_dppass == dppass)
		return;
	rp.stencil_sfail = sfail;
	rp.stencil_dpfail = dpfail;
	rp.stencil_dppass = dppass;
	RP_GL (glStencilOp_fp (sfail, dpfail, dppass));
}

void R_SetColorMask (qboolean r, qboolean g, qboolean b, qboolean a)
{
	if (rp.color_mask[0] == !!r && rp.color_mask[1] == !!g &&
	    rp.color_mask[2] == !!b && rp.color_mask[3] == !!a)
		return;
	rp.color_mask[0] = r ? true : false;
	rp.color_mask[1] = g ? true : false;
	rp.color_mask[2] = b ? true : false;
	rp.color_mask[3] = a ? true : false;
	RP_GL (glColorMask_fp (r ? GL_TRUE : GL_FALSE, g ? GL_TRUE : GL_FALSE,
			b ? GL_TRUE : GL_FALSE, a ? GL_TRUE : GL_FALSE));
}

void R_SetAlphaToCoverage (qboolean enable)
{
	if (rp.alpha_to_coverage == !!enable)
		return;
	rp.alpha_to_coverage = enable ? true : false;
	if (rp.alpha_to_coverage)
		RP_GL (glEnable_fp (GL_SAMPLE_ALPHA_TO_COVERAGE));
	else
		RP_GL (glDisable_fp (GL_SAMPLE_ALPHA_TO_COVERAGE));
}

void GL_SetSampleShading (float frac)
{
#ifdef USE_SDL_GPU

	if (R_GPU ())
	{
		if (frac > 0.0f)
			RG_NoteUnhandled ("vid_fsaamode (SDL_GPU has no sample-rate shading)");
		return;
	}
#endif
#ifndef USE_GLES
	if (frac > 0.0f)
	{
		RP_GL (glEnable_fp (GL_SAMPLE_SHADING));
		RP_GL (glMinSampleShading_fp (frac));
	}
	else
	{
		RP_GL (glDisable_fp (GL_SAMPLE_SHADING));
	}
#else
	(void) frac;
#endif
}

void R_UseProgram (GLuint program)
{
	if (rp.program_known && rp.program == program)
		return;
	rp.program = program;
	rp.program_known = true;
	RP_GL (glUseProgram_fp (program));
}

void R_PipelineForgetProgram (void)
{
	rp.program_known = false;
}

const rpipestate_t *R_PipelineState (void)
{
	return &rp;
}

void R_BindPipeline (const rpipeline_t *p)
{
	R_UseProgram (p->program);

	R_SetBlend (p->blend);
	if (p->blend)
		R_SetBlendFunc (p->blend_src, p->blend_dst);

	R_SetDepthTest (p->depth_test);
	R_SetDepthMask (p->depth_write);
	if (p->depth_func != RP_KEEP_ENUM)
		R_SetDepthFunc (p->depth_func);

	if (p->cull_face != RP_KEEP_ENUM)
		R_SetCullFace (p->cull_face);
	R_SetCull (p->cull);

	if (p->polygon_mode != RP_KEEP_ENUM)
		R_SetPolygonMode (p->polygon_mode);

	R_SetAlphaToCoverage (p->alpha_to_coverage);
}

void R_PipelineResetState (void)
{
	int i;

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

	rp.blend = false;
	for (i = 0; i < RP_MAX_BLEND_TARGETS; i++)
	{
		rp.blend_src[i] = rp.blend_eff_src[i] = GL_ONE;
		rp.blend_dst[i] = rp.blend_eff_dst[i] = GL_ZERO;
	}
	rp.depth_test = false;
	rp.depth_mask = true;
	rp.depth_func = GL_LESS;
	rp.depth_near = 0.0;
	rp.depth_far = 1.0;
	rp.cull = false;
	rp.cull_face = GL_BACK;
	rp.polygon_mode = GL_FILL;
	rp.poly_offset_fill = false;
	rp.poly_offset_line = false;
	rp.poly_factor = 0.0f;
	rp.poly_units = 0.0f;
	rp.stencil_test = false;
	rp.stencil_func = GL_ALWAYS;
	rp.stencil_ref = 0;
	rp.stencil_mask = ~0u;
	rp.stencil_sfail = GL_KEEP;
	rp.stencil_dpfail = GL_KEEP;
	rp.stencil_dppass = GL_KEEP;
	rp.color_mask[0] = true;
	rp.color_mask[1] = true;
	rp.color_mask[2] = true;
	rp.color_mask[3] = true;
	rp.alpha_to_coverage = false;
	rp.program = 0;
	rp.program_known = true;
}

/* gl_texbind.c */
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE	0x9100
#endif

enum {
	RT_T2D = 0,
	RT_T3D,
	RT_T2DMS,
	RT_TCUBE,
	RT_NUM_TARGETS
};

static GLuint	bound[RT_MAX_TEXTURE_UNITS][RT_NUM_TARGETS];
static GLuint	active_unit;

static int RT_TargetIndex (GLenum target)
{
	switch (target)
	{
	case GL_TEXTURE_2D:			return RT_T2D;
	case GL_TEXTURE_3D:			return RT_T3D;
	case GL_TEXTURE_2D_MULTISAMPLE:	return RT_T2DMS;
	case GL_TEXTURE_CUBE_MAP:		return RT_TCUBE;
	default:				return -1;
	}
}

static void RT_Activate (GLuint slot)
{
	if (active_unit == slot)
		return;
	active_unit = slot;
#ifdef USE_SDL_GPU

	if (R_GPU ())
		return;
#endif
	glActiveTexture_fp (GL_TEXTURE0 + slot);
}

static void RT_Bind (GLuint slot, GLenum target, GLuint texture)
{
	int ti = RT_TargetIndex (target);

#ifdef USE_SDL_GPU

	if (R_GPU ())
	{
		RG_BindTexture (slot, target, texture);
		if (slot < RT_MAX_TEXTURE_UNITS && ti >= 0)
			bound[slot][ti] = texture;
		c_texbinds++;
		return;
	}
#endif
	if (slot < RT_MAX_TEXTURE_UNITS && ti >= 0)
	{
		if (bound[slot][ti] == texture)
			return;
		bound[slot][ti] = texture;
	}

	RT_Activate (slot);

	c_texbinds++;
	glBindTexture_fp (target, texture);
}

void R_BindTextures (GLuint first, GLsizei count, const GLuint *textures)
{
	GLsizei i;

	for (i = 0; i < count; i++)
		RT_Bind (first + i, GL_TEXTURE_2D, textures[i]);

	RT_Activate (0);
}

void R_BindTextureSlot (GLuint slot, GLuint texture)
{
	RT_Bind (slot, GL_TEXTURE_2D, texture);
	RT_Activate (0);
}

void R_BindTextureTarget (GLuint slot, GLenum target, GLuint texture)
{
	RT_Bind (slot, target, texture);
	RT_Activate (0);
}

void R_BindTextureForEdit (GLenum target, GLuint texture)
{
	RT_Bind (0, target, texture);
	RT_Activate (0);
}

GLuint R_EditBinding (GLenum target)
{
	int ti;

	if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)
		target = GL_TEXTURE_CUBE_MAP;
	ti = RT_TargetIndex (target);
	return ti < 0 ? GL_UNUSED_TEXTURE : bound[0][ti];
}

void R_ResetTextureBindings (void)
{
	int u, t;

	for (u = 0; u < RT_MAX_TEXTURE_UNITS; u++)
		for (t = 0; t < RT_NUM_TARGETS; t++)
			bound[u][t] = GL_UNUSED_TEXTURE;
}

void R_DeleteTextures (GLsizei n, const GLuint *textures)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_DeleteTextures (n, textures);
		R_ResetTextureBindings ();
		return;
	}
#endif
	glDeleteTextures_fp (n, textures);
	R_ResetTextureBindings ();
}

void R_TexBind_Init (void)
{
	R_ResetTextureBindings ();
	active_unit = 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return;
#endif
	glActiveTexture_fp (GL_TEXTURE0);
}

void R_TexBind_Shutdown (void)
{
	R_ResetTextureBindings ();
}

#ifndef USE_GLES
/* gl_buffer.c */
typedef struct {
	GLuint		buffer;
	GLintptr	offset;
	GLsizeiptr	size;
} bufferrange_t;

#define CACHED_BUFFER_RANGES	8
static bufferrange_t ssbo_ranges[CACHED_BUFFER_RANGES];
static bufferrange_t ubo_ranges[CACHED_BUFFER_RANGES];

void GL_BindBufferRange (GLenum target, GLuint index,
			 GLuint buffer, GLintptr offset, GLsizeiptr size)
{
	bufferrange_t *cache = NULL;

#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_BindBufferRange (target, index, buffer, offset, size);
		return;
	}
#endif
	if (target == GL_SHADER_STORAGE_BUFFER && index < CACHED_BUFFER_RANGES)
		cache = &ssbo_ranges[index];
	else if (target == GL_UNIFORM_BUFFER && index < CACHED_BUFFER_RANGES)
		cache = &ubo_ranges[index];

	if (cache &&
	    cache->buffer == buffer &&
	    cache->offset == offset &&
	    cache->size   == size)
		return;

	if (cache)
	{
		cache->buffer = buffer;
		cache->offset = offset;
		cache->size   = size;
	}

	glBindBufferRange_fp (target, index, buffer, offset, size);
}

void GL_BindBufferBase (GLenum target, GLuint index, GLuint buffer)
{
	bufferrange_t *cache = NULL;

#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_BindBufferBase (target, index, buffer);
		return;
	}
#endif
	if (target == GL_SHADER_STORAGE_BUFFER && index < CACHED_BUFFER_RANGES)
		cache = &ssbo_ranges[index];
	else if (target == GL_UNIFORM_BUFFER && index < CACHED_BUFFER_RANGES)
		cache = &ubo_ranges[index];

	if (cache)
	{
		cache->buffer = buffer;
		cache->offset = 0;
		cache->size   = 0;
	}

	glBindBufferBase_fp (target, index, buffer);
}

void GL_BindBuffersRange (GLenum target, GLuint first, GLsizei count,
			  const GLuint *buffers,
			  const GLintptr *offsets,
			  const GLsizeiptr *sizes)
{
	GLsizei i;

#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		for (i = 0; i < count; i++)
			RG_BindBufferRange (target, first + i, buffers[i], offsets[i], sizes[i]);
		return;
	}
#endif
	if (gl_multi_bind_able)
	{
		bufferrange_t *cache = NULL;
		if (target == GL_SHADER_STORAGE_BUFFER)
			cache = ssbo_ranges;
		else if (target == GL_UNIFORM_BUFFER)
			cache = ubo_ranges;

		if (cache)
		{
			for (i = 0; i < count && first + i < CACHED_BUFFER_RANGES; i++)
			{
				bufferrange_t *slot = &cache[first + i];
				slot->buffer = buffers[i];
				slot->offset = offsets[i];
				slot->size   = sizes[i];
			}
		}
		glBindBuffersRange_fp (target, first, count, buffers, offsets, sizes);
		return;
	}

	for (i = 0; i < count; i++)
		GL_BindBufferRange (target, first + i, buffers[i], offsets[i], sizes[i]);
}

void GL_ForgetBuffer (GLuint handle)
{
	int i;

	if (!handle)
		return;

	for (i = 0; i < CACHED_BUFFER_RANGES; i++)
	{
		if (ssbo_ranges[i].buffer == handle)
		{
			ssbo_ranges[i].buffer = 0;
			ssbo_ranges[i].offset = 0;
			ssbo_ranges[i].size   = 0;
		}
		if (ubo_ranges[i].buffer == handle)
		{
			ubo_ranges[i].buffer = 0;
			ubo_ranges[i].offset = 0;
			ubo_ranges[i].size   = 0;
		}
	}
}

void GL_ClearBufferBindings (void)
{
	int i;

	for (i = 0; i < CACHED_BUFFER_RANGES; i++)
	{
		ssbo_ranges[i].buffer = 0;
		ssbo_ranges[i].offset = 0;
		ssbo_ranges[i].size   = 0;
		ubo_ranges[i].buffer = 0;
		ubo_ranges[i].offset = 0;
		ubo_ranges[i].size   = 0;
	}
}
#endif
