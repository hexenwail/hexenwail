/*
 * gl_ssao.c -- r_ssao: entity contact occlusion (GitHub #188)
 *
 * A port of vkQuake's Quake/r_ssao.c (GPL-2.0-or-later; shaders in
 * engine/shaders/ssao_*.glsl, whose GTAO core is Intel's MIT-licensed XeGTAO,
 * notice in ssao.inc).  vkQuake calls it "experimental screen-space contact
 * occlusion: entity occluders, world receivers", and that scope is the point:
 * the world's own corners are already shaded by its baked lightmaps, so a
 * general SSAO would darken them twice.  What the lightmaps cannot know is a
 * monster, an item or a door standing on that world.  So GTAO is evaluated
 * twice per world pixel -- against the world's depth alone and against the
 * scene's -- and only the ratio, the occlusion the entities ADD, is applied,
 * and only to world pixels.
 *
 * The frame, inside R_RenderScene:
 *   R_DrawWorld          -> R_SSAO_CaptureWorld: snapshot depth, "prepare"
 *   R_DrawEntitiesOnList -> R_SSAO_Apply: snapshot depth again, then
 *                           mip, evaluate, filter x2, composite
 *
 * Where it departs from vkQuake:
 *   - depth reaches the compute stages as two blits into single-sample
 *     DEPTH24_STENCIL8 textures, the scene's own format.  A world pixel is a
 *     receiver when the two are bitwise equal, which replaces vkQuake's
 *     stencil entity mask.  Under MSAA the blit resolves one sample, which an
 *     occlusion estimate tolerates (soft particles, which need the exact depth
 *     the test compared against, decline MSAA instead);
 *   - depth is linearised as z = zb / (za - d), the R_SoftParticleParams form,
 *     so forward-Z, reversed-Z and split depth ranges all work;
 *   - rows: see ssao.inc;
 *   - no subgroups (see ssao_mip_comp.glsl), no FP16, no debug views.
 * Desktop GL 4.3 only: compute and image load/store.  The ES/WebGL2 tier
 * compiles the stubs at the bottom.
 */

#include "quakedef.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_postprocess.h"
#include "gl_matrix.h"
#include "gl_vbo.h"	/* R_DrawArrays: the composite's draw (#340 P5a-1) */
#include "gl_ssao.h"
#include "gl_fbo.h"	/* the depth snapshots, through the seam (#340 P5a-1) */
#include "gl_compute.h"	/* dispatch, barriers, program deletes (#340 P5a-1) */
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* R_GPU (), the SsaoParams mirror, RG_DepthSampled (#340 P5e) */
#endif

#ifndef CLAMP
#define CLAMP(min,val,max) ((val) < (min) ? (min) : ((val) > (max) ? (max) : (val)))
#endif
extern float	r_fog_density;	/* gl_fog.c: the world shader's, this frame */
extern float	r_fog_start;

/* 0 off; 1 low (half resolution), 2 medium, 3 high -- vkQuake's ladder. */
cvar_t	r_ssao = {"r_ssao", "0", CVAR_ARCHIVE};
static cvar_t	r_ssao_radius = {"r_ssao_radius", "32", CVAR_ARCHIVE};
static cvar_t	r_ssao_strength = {"r_ssao_strength", "1.0", CVAR_ARCHIVE};
/* vkQuake's ENTITY_SSAO_DEBUG views, kept in the release build: 1 the
 * occlusion multiplier alone (white = none), 2 the receiver mask (white =
 * an entity's own pixel, which takes no occlusion). */
static cvar_t	r_ssao_debug = {"r_ssao_debug", "0", CVAR_NONE};

void R_SSAO_Init (void)
{
	Cvar_RegisterVariable (&r_ssao);
	Cvar_RegisterVariable (&r_ssao_radius);
	Cvar_RegisterVariable (&r_ssao_strength);
	Cvar_RegisterVariable (&r_ssao_debug);
}

#ifndef USE_GLES

/* The six stages are engine/shaders/ssao_*.glsl, built by id (RPROG_SSAO_*,
 * gl_shader.c's rprog_defs) with the desktop tier header, TIER_CORE. */
#define SSAO_UBO_BINDING	3	/* 0 Hi-Z, 1 and 2 the shared vert/frag blocks, 4 CullParams */
#define SSAO_TEX_UNIT		8	/* the shaders' TEXBIND(8..11): clear of the units draws cache */
#define SSAO_PYRAMID_LEVELS	5
/* Tile tags: one bit per 128x128 AO tile, 8x4 tiles per texel.  16x16 texels
 * covers a 16384x8192 AO target; R_SSAO_Apply clears them from a buffer this
 * size. */
#define SSAO_MISMATCH_MAX	16

typedef struct
{
	float	viewport[4];	/* xy AO size, zw ndc -> view multiplier */
	float	projection[4];	/* xy ndc -> view offset, w AO scale */
	float	settings[4];	/* x radius / fog start, y strength, z fog density / final flag, w slices */
	float	depthlin[4];	/* x za, y zb, z clear depth, w full-res height */
} ssao_params_t;

static GLuint	ss_world_tex, ss_scene_tex, ss_world_fbo, ss_scene_fbo;
static GLuint	ss_pyramid, ss_ao, ss_filtered, ss_edges, ss_mismatch, ss_hilbert;
static GLuint	ss_prep_prog, ss_mip_prog, ss_eval_prog[3], ss_filter_prog, ss_comp_prog;
static GLuint	ss_ubo, ss_vao;
static int	ss_w, ss_h, ss_scale, ss_aow, ss_aoh, ss_levels;
static int	ss_mismatch_w, ss_mismatch_h;
static qboolean	ss_failed;		/* a program or target could not be built; until restart */
static qboolean	ss_world_valid;		/* CaptureWorld ran this frame */
/* What ss_ubo holds; under -gpu the registered SsaoParams mirror, flushed at
 * each SS_Upload: each dispatch pushes the copy flushed before it, and the
 * composite's draw snapshots its own as it is recorded (#340 P5e). */
static ssao_params_t	ss_params;
/* Why this device cannot run r_ssao, or NULL (decision 12, #340 P5e): asked
 * once per device (SS_DeviceWhy), printed once when r_ssao asks for SSAO
 * there, and renderer_status says it whatever r_ssao is, with the scenes it
 * held SSAO off for.  Only the -gpu probes can set it; on GL they are always
 * true. */
static const char	*ss_unsupported;
static qboolean		ss_probed, ss_said;
static unsigned long	ss_unsupported_scenes, ss_scenes;
#ifdef USE_SDL_GPU
/* Scenes held off under -gpu MSAA (#340 P6d, Q9), and whether that was said */
static unsigned long	ss_msaa_scenes;
static qboolean		ss_msaa_said;
#endif

static void SS_DeleteTargets (void)
{
	GLuint	*tex[] = { &ss_world_tex, &ss_scene_tex, &ss_pyramid, &ss_ao, &ss_filtered,
			   &ss_edges, &ss_mismatch, &ss_hilbert };
	size_t	i;

	for (i = 0; i < sizeof(tex) / sizeof(tex[0]); i++)
	{
		if (*tex[i])
		{
			R_DeleteTextures (1, tex[i]);
			*tex[i] = 0;
		}
	}
	if (ss_world_fbo) { R_DeleteFramebuffers (1, &ss_world_fbo); ss_world_fbo = 0; }
	if (ss_scene_fbo) { R_DeleteFramebuffers (1, &ss_scene_fbo); ss_scene_fbo = 0; }
	ss_w = ss_h = ss_scale = 0;
}

void R_SSAO_Shutdown (void)
{
	int	i;

	SS_DeleteTargets ();
	R_PipelineForgetProgram ();	/* GL reuses program names */
	if (ss_prep_prog) { R_DeleteProgram (ss_prep_prog); ss_prep_prog = 0; }
	if (ss_mip_prog) { R_DeleteProgram (ss_mip_prog); ss_mip_prog = 0; }
	for (i = 0; i < 3; i++)
		if (ss_eval_prog[i]) { R_DeleteProgram (ss_eval_prog[i]); ss_eval_prog[i] = 0; }
	if (ss_filter_prog) { R_DeleteProgram (ss_filter_prog); ss_filter_prog = 0; }
	if (ss_comp_prog) { R_DeleteProgram (ss_comp_prog); ss_comp_prog = 0; }
	if (ss_ubo) { GL_ForgetBuffer (ss_ubo); R_DeleteBuffers (1, &ss_ubo); ss_ubo = 0; }
	if (ss_vao) { R_DeleteVertexArrays (1, &ss_vao); ss_vao = 0; }
	ss_failed = false;
	ss_world_valid = false;
	ss_probed = ss_said = false;	/* a vid_restart may bring another device */
#ifdef USE_SDL_GPU
	ss_msaa_said = false;
#endif
}

static void SS_BindBlock (GLuint prog)
{
	GLuint	blk;

#ifdef USE_SDL_GPU
	/* The SPIR-V fixes the block's slot; SS_BuildPrograms registers the
	 * mirror (#340 P5e). */
	if (R_GPU ())
		return;
#endif
	if (!prog || !glGetUniformBlockIndex_fp || !glUniformBlockBinding_fp)
		return;
	blk = glGetUniformBlockIndex_fp (prog, "SsaoParams");
	if (blk != GL_INVALID_INDEX)
		glUniformBlockBinding_fp (prog, blk, SSAO_UBO_BINDING);
}

/* The composite fragment shader declares its samplers with FRAG_TEX, whose
 * plain (GL) arm is empty -- ES 3.00 rejects layout(binding=) on samplers --
 * so the texture units are assigned here, once, at program build.  The units
 * are SSAO_TEX_UNIT + 0..3, the same units SS_BindTex uses at draw time, in
 * sampler order.  GitHub #448. */
static void SS_BindSamplers (void)
{
	GLint	loc;

	R_UseProgram (ss_comp_prog);
	loc = R_ProgramSamplerLoc (ss_comp_prog, "u_world_depth");
	R_ProgramSamplerUnit (ss_comp_prog, loc, "u_world_depth", SSAO_TEX_UNIT);
	loc = R_ProgramSamplerLoc (ss_comp_prog, "u_scene_depth");
	R_ProgramSamplerUnit (ss_comp_prog, loc, "u_scene_depth", SSAO_TEX_UNIT + 1);
	loc = R_ProgramSamplerLoc (ss_comp_prog, "filtered_ao");
	R_ProgramSamplerUnit (ss_comp_prog, loc, "filtered_ao", SSAO_TEX_UNIT + 2);
	loc = R_ProgramSamplerLoc (ss_comp_prog, "prepared_depth");
	R_ProgramSamplerUnit (ss_comp_prog, loc, "prepared_depth", SSAO_TEX_UNIT + 3);
	R_UseProgram (0);
#ifdef USE_SDL_GPU
	/* The compute stages' units, which their TEXBIND2 already says to GL;
	 * the Vulkan SPIR-V keeps only the slot, and a sampler with no unit
	 * reads a placeholder (#340 P5e).  -gpu alone, so GL's calls are what
	 * they were. */
	if (R_GPU ())
	{
		int	q;

		loc = R_ProgramSamplerLoc (ss_prep_prog, "u_world_depth");
		R_ProgramSamplerUnit (ss_prep_prog, loc, "u_world_depth", SSAO_TEX_UNIT);
		loc = R_ProgramSamplerLoc (ss_mip_prog, "u_scene_depth");
		R_ProgramSamplerUnit (ss_mip_prog, loc, "u_scene_depth", SSAO_TEX_UNIT);
		for (q = 0; q < 3; q++)
		{
			loc = R_ProgramSamplerLoc (ss_eval_prog[q], "world_depth");
			R_ProgramSamplerUnit (ss_eval_prog[q], loc, "world_depth", SSAO_TEX_UNIT);
			loc = R_ProgramSamplerLoc (ss_eval_prog[q], "hilbert_lut");
			R_ProgramSamplerUnit (ss_eval_prog[q], loc, "hilbert_lut", SSAO_TEX_UNIT + 1);
			loc = R_ProgramSamplerLoc (ss_eval_prog[q], "depth_mismatch");
			R_ProgramSamplerUnit (ss_eval_prog[q], loc, "depth_mismatch", SSAO_TEX_UNIT + 2);
		}
		loc = R_ProgramSamplerLoc (ss_filter_prog, "source");
		R_ProgramSamplerUnit (ss_filter_prog, loc, "source", SSAO_TEX_UNIT);
		loc = R_ProgramSamplerLoc (ss_filter_prog, "edges");
		R_ProgramSamplerUnit (ss_filter_prog, loc, "edges", SSAO_TEX_UNIT + 1);
	}
#endif
}

static qboolean SS_BuildPrograms (void)
{
	/* r_ssao 1..3 indexes ss_eval_prog[quality - 1]: one program per
	 * QUALITY, all built together */
	static const rprog_id_t eval_id[3] = {
		RPROG_SSAO_EVALUATE_Q1, RPROG_SSAO_EVALUATE_Q2, RPROG_SSAO_EVALUATE_Q3
	};
	int	q;

	if (ss_comp_prog)
		return true;

	ss_prep_prog = R_Program_Create (RPROG_SSAO_PREPARE);
	ss_mip_prog = R_Program_Create (RPROG_SSAO_MIP);
	for (q = 0; q < 3; q++)
		ss_eval_prog[q] = R_Program_Create (eval_id[q]);
	ss_filter_prog = R_Program_Create (RPROG_SSAO_FILTER);
	ss_comp_prog = R_Program_Create (RPROG_SSAO_COMPOSITE);

	if (!ss_prep_prog || !ss_mip_prog || !ss_eval_prog[0] || !ss_eval_prog[1] ||
	    !ss_eval_prog[2] || !ss_filter_prog || !ss_comp_prog)
	{
		Con_Printf ("r_ssao: a shader failed to build, disabling until vid_restart\n");
		return false;
	}
	SS_BindBlock (ss_prep_prog);
	SS_BindBlock (ss_mip_prog);
	for (q = 0; q < 3; q++)
		SS_BindBlock (ss_eval_prog[q]);
	SS_BindBlock (ss_filter_prog);
	SS_BindBlock (ss_comp_prog);
	SS_BindSamplers ();

#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_UniformBlockRegister ("SsaoParams", &ss_params, sizeof(ss_params));
	else
#endif
	{
		R_GenBuffers (1, &ss_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, ss_ubo);
		R_BufferData (GL_UNIFORM_BUFFER, sizeof(ssao_params_t), NULL, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}
	R_GenVertexArrays (1, &ss_vao);
	return true;
}

static GLuint SS_Tex2D (GLsizei levels, GLenum fmt, int w, int h, GLenum min_filter)
{
	GLuint	t;

	R_GenTextures (1, &t);
	R_BindTextureForEdit (GL_TEXTURE_2D, t);
	R_TexStorage2D (GL_TEXTURE_2D, t, levels, fmt, w, h);
	R_TexSetFilter (GL_TEXTURE_2D, t, min_filter, GL_NEAREST);
	R_TexSetWrap (GL_TEXTURE_2D, t, GL_CLAMP_TO_EDGE);
	return t;
}

/* A depth snapshot: the scene's own DEPTH24_STENCIL8, so glBlitFramebuffer
 * accepts it, behind a depth-only FBO it is the blit destination of. */
static qboolean SS_DepthTarget (int w, int h, GLuint *tex, GLuint *fbo)
{
	GLenum	none = GL_NONE, status;
	GLuint	prev;

	*tex = SS_Tex2D (1, GL_DEPTH24_STENCIL8, w, h, GL_NEAREST);
	prev = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	R_GenFramebuffers (1, fbo);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, *fbo);
	R_FramebufferTexture2D (GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, *tex, 0);
	R_DrawBuffers (1, &none);
	status = R_CheckFramebufferStatus (GL_DRAW_FRAMEBUFFER);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, prev);
	return status == GL_FRAMEBUFFER_COMPLETE;
}

/* vkQuake's 64x64 Hilbert-curve index: the spatial noise of the evaluate
 * pass, repeating every 64 pixels. */
static void SS_UploadHilbert (void)
{
	static unsigned short	data[64 * 64];
	unsigned int		x, y;

	for (y = 0; y < 64; ++y)
		for (x = 0; x < 64; ++x)
		{
			unsigned int px = x, py = y, index = 0, level;
			for (level = 32; level; level /= 2)
			{
				unsigned int rx = (px & level) != 0, ry = (py & level) != 0;
				index += level * level * ((3 * rx) ^ ry);
				if (!ry)
				{
					unsigned int temp;
					if (rx)
					{
						px = 63 - px;
						py = 63 - py;
					}
					temp = px;
					px = py;
					py = temp;
				}
			}
			data[y * 64 + x] = (unsigned short)index;
		}
#ifdef USE_SDL_GPU
	/* SDL_GPU refuses SAMPLER usage on an 8- or 16-bit integer format
	 * (SDL_gpu.c: "usage cannot contain SAMPLER for textures with an
	 * integer format"), and R32UI is not one; the shader's usampler2D reads
	 * either the same (#340 P5e). */
	if (R_GPU ())
	{
		static GLuint	wide[64 * 64];

		for (x = 0; x < 64 * 64; x++)
			wide[x] = data[x];
		ss_hilbert = SS_Tex2D (1, GL_R32UI, 64, 64, GL_NEAREST);
		R_TexSubImage2D (GL_TEXTURE_2D, ss_hilbert, 0, 0, 0, 64, 64, GL_RED_INTEGER, GL_UNSIGNED_INT, wide);
		return;
	}
#endif
	ss_hilbert = SS_Tex2D (1, GL_R16UI, 64, 64, GL_NEAREST);
	R_TexSubImage2D (GL_TEXTURE_2D, ss_hilbert, 0, 0, 0, 64, 64, GL_RED_INTEGER, GL_UNSIGNED_SHORT, data);
}

static qboolean SS_EnsureTargets (int w, int h, int scale)
{
	int	m;

	if (ss_pyramid && w == ss_w && h == ss_h && scale == ss_scale)
		return true;
	SS_DeleteTargets ();

	ss_w = w;
	ss_h = h;
	ss_scale = scale;
	ss_aow = (w + scale - 1) / scale;
	ss_aoh = (h + scale - 1) / scale;
	for (ss_levels = 1, m = q_max (ss_aow, ss_aoh); m > 1 && ss_levels < SSAO_PYRAMID_LEVELS; m >>= 1)
		ss_levels++;
	ss_mismatch_w = (ss_aow + 1023) / 1024;
	ss_mismatch_h = (ss_aoh + 511) / 512;
	if (ss_mismatch_w > SSAO_MISMATCH_MAX || ss_mismatch_h > SSAO_MISMATCH_MAX)
	{
		Con_Printf ("r_ssao: %dx%d is past the tile-tag limit, disabling\n", w, h);
		return false;
	}

	if (!SS_DepthTarget (w, h, &ss_world_tex, &ss_world_fbo) ||
	    !SS_DepthTarget (w, h, &ss_scene_tex, &ss_scene_fbo))
	{
		Con_Printf ("r_ssao: depth snapshot FBO incomplete, disabling\n");
		SS_DeleteTargets ();
		return false;
	}
	ss_pyramid = SS_Tex2D (ss_levels, GL_RG16F, ss_aow, ss_aoh, GL_NEAREST_MIPMAP_NEAREST);
	R_TexParameteri (GL_TEXTURE_2D, ss_pyramid, GL_TEXTURE_MAX_LEVEL, ss_levels - 1);
	ss_ao = SS_Tex2D (1, GL_R8, ss_aow, ss_aoh, GL_NEAREST);
	ss_filtered = SS_Tex2D (1, GL_R8, ss_aow, ss_aoh, GL_NEAREST);
	ss_edges = SS_Tex2D (1, GL_R8, ss_aow, ss_aoh, GL_NEAREST);
	ss_mismatch = SS_Tex2D (1, GL_R32UI, ss_mismatch_w, ss_mismatch_h, GL_NEAREST);
#ifdef USE_SDL_GPU
	/* SDL_GPU fixes a texture's usage when it is made, and the prepare
	 * binds mip 0 write-only before the mip pass binds it read-write: say
	 * the read-write use first, or the pyramid is made without it and made
	 * again at the mip pass, the prepared depth lost (#340 P5e). */
	if (R_GPU ())
	{
		R_BindImageTexture (0, ss_pyramid, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RG16F);
		R_BindImageTexture (1, ss_mismatch, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
		R_BindImageTexture (0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
		R_BindImageTexture (1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
	}
#endif
	SS_UploadHilbert ();
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);
	return true;
}

/* False when the snapshot was not made: the -gpu arm declines a depth blit
 * it cannot do (rg_target.c), and what reads the snapshot must not run on
 * the last one (#340 P6d). */
static qboolean SS_Blit (GLuint dst_fbo)
{
	GLuint		prev_draw, prev_read;
	qboolean	ok;

	prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, dst_fbo);
	ok = R_BlitFramebuffer (0, 0, ss_w, ss_h, 0, 0, ss_w, ss_h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev_read);
	return ok;
}

static void SS_Upload (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("SsaoParams");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, ss_ubo);
	R_BufferSubData (GL_UNIFORM_BUFFER, 0, sizeof(ss_params), &ss_params);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, SSAO_UBO_BINDING, ss_ubo);
}

/* Drop every image binding a pass made.  A texture left bound as a writable
 * image while a later pass samples it reads as a feedback hazard to the
 * driver. */
static void SS_UnbindImages (int count)
{
	int	i;

	for (i = 0; i < count; i++)
		R_BindImageTexture (i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
}

static void SS_BindTex (int unit, GLuint tex)
{
	R_BindTextureSlot (SSAO_TEX_UNIT + unit, tex);
}

static void SS_UnbindTex (int count)
{
	int	i;

	for (i = 0; i < count; i++)
		SS_BindTex (i, 0);
}

/* Everything SSAO needs but the scene FBO, which PP_NeedsPostProcess raises
 * on this answer (#539): asked before the frame's FBO exists, so it cannot
 * ask for it, and a driver that could never run SSAO is not handed a post
 * chain it would only pay for. */
/* True on GL.  Under -gpu: mip 0 is read and written in one dispatch and
 * the tile tags take imageAtomicOr, which want SIMULTANEOUS_READ_WRITE
 * storage; the AO targets want R8 storage; and the snapshots are sampled,
 * which a depth format the device only renders to is not.  SDL_GPU has no
 * query for image atomics: R32UI's are assumed, as Vulkan requires them of
 * any device with R32UI storage (to be checked on P7's D3D12 and Metal).
 * The answers are the device's, so they are asked once. */
static const char *SS_DeviceWhy (void)
{
	if (ss_probed)
		return ss_unsupported;
	ss_probed = true;
	ss_unsupported = NULL;
#ifdef USE_SDL_GPU
	if (R_GPU () && !RG_DepthSampled ())
		ss_unsupported = "a scene depth it cannot sample";
	else
#endif
	if (!R_StorageFormatOk (GL_RG16F, GL_TEXTURE_2D, GL_READ_WRITE))
		ss_unsupported = "no read-write RG16F storage image";
	else if (!R_StorageFormatOk (GL_R8, GL_TEXTURE_2D, GL_WRITE_ONLY))
		ss_unsupported = "no R8 storage image";
	else if (!R_StorageFormatOk (GL_R32UI, GL_TEXTURE_2D, GL_READ_WRITE))
		ss_unsupported = "no read-write R32UI storage image";
	return ss_unsupported;
}

qboolean R_SSAO_WantsSceneFBO (void)
{
	const char	*why;

	if (!(r_ssao.integer > 0 && !ss_failed &&
	      gl_renderer_caps.compute_shaders && glBindImageTexture_fp &&
	      glBlitFramebuffer_fp && glTexStorage2D_fp))
		return false;
	why = SS_DeviceWhy ();
	if (why && !ss_said)
	{
		ss_said = true;
		Con_Printf ("r_ssao: this device has %s, SSAO is off\n", why);
	}
	return why == NULL;
}

void R_SSAO_Status (void)
{
	const char	*state;

	if (!(gl_renderer_caps.compute_shaders && glBindImageTexture_fp &&
	      glBlitFramebuffer_fp && glTexStorage2D_fp))
		state = "no compute or image load/store here";
	else if (SS_DeviceWhy ())
		state = SS_DeviceWhy ();
	else if (ss_failed)
		state = "failed until vid_restart";
	else
		state = "available";
	Con_Printf ("[RENDERER] SSAO: r_ssao %d, %s; since boot %lu scenes with it, %lu held off by the "
		    "device\n", r_ssao.integer, state, ss_scenes, ss_unsupported_scenes);
#ifdef USE_SDL_GPU
	if (R_GPU ())
		Con_Printf ("[RENDERER] SSAO under -gpu: %lu scenes held off by MSAA (no multisample depth "
			    "resolve)\n", ss_msaa_scenes);
#endif
}

/* Under -gpu a multisampled scene's depth cannot reach the compute
 * stages: SDL_GPU resolves no depth and samples nothing multisampled, where
 * GL's blit resolves one sample (#340 P6d, Q9).  SSAO is off there, said
 * once and counted.  SS_Active asks this once per scene, from the capture:
 * the apply asks only after a capture that ran. */
static qboolean SS_MsaaHeld (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU () && GL_PostProcess_SceneFBOSamples () > 1)
	{
		ss_msaa_scenes++;
		if (!ss_msaa_said)
		{
			ss_msaa_said = true;
			Con_Printf ("r_ssao: off with MSAA under -gpu (no multisample depth resolve); "
				    "vid_fsaa 0 for SSAO\n");
		}
		return true;
	}
#endif
	return false;
}

static qboolean SS_Active (void)
{
	return R_SSAO_WantsSceneFBO () && GL_GetSceneFBO () != 0 && !SS_MsaaHeld ();
}

/* The R_SoftParticleParams linearisation, from the matrices in force for the
 * world pass, plus the value a cleared pixel holds. */
static qboolean SS_DepthLinearisation (float *za, float *zb, float *clear_depth)
{
	float	proj[16], a, b, range;

	GL_GetProjection (proj);
	if (proj[11] == 0.0f || proj[14] == 0.0f)
		return false;	/* orthographic: no 1/z to invert */
	if (gl_clipcontrol_able)
	{
		a = -proj[10];
		b = -proj[14];
	}
	else
	{
		a = 0.5f - 0.5f * proj[10];
		b = -0.5f * proj[14];
	}
	range = gldepthmax - gldepthmin;
	if (range == 0.0f)
		return false;
	*za = a * range + gldepthmin;
	*zb = b * range;
	*clear_depth = gl_clipcontrol_able ? 0.0f : 1.0f;
	return true;
}

void R_SSAO_CaptureWorld (void)
{
	int	w, h, quality, scale;
	float	za, zb, clear_depth;

	ss_world_valid = false;
	if (!SS_Active ())
	{
		if (r_ssao.integer > 0 && ss_unsupported)
			ss_unsupported_scenes++;
		return;
	}
	if (!GL_PostProcess_GetSceneSize (&w, &h) || w <= 0 || h <= 0)
		return;
	if (!SS_DepthLinearisation (&za, &zb, &clear_depth))
		return;
	if (!SS_BuildPrograms () || !SS_EnsureTargets (w, h, (r_ssao.integer <= 1) ? 2 : 1))
	{
		ss_failed = true;
		return;
	}
	quality = (int) CLAMP (1, r_ssao.integer, 3);
	scale = ss_scale;

	if (!SS_Blit (ss_world_fbo))
		return;

	memset (&ss_params, 0, sizeof(ss_params));
	ss_params.viewport[0] = (float)ss_aow;
	ss_params.viewport[1] = (float)ss_aoh;
	ss_params.projection[3] = (float)scale;
	ss_params.settings[0] = CLAMP (1.0f, r_ssao_radius.value, 128.0f);
	ss_params.settings[1] = CLAMP (0.0f, r_ssao_strength.value, 1.0f);
	ss_params.settings[3] = (float) q_max (quality, 2);
	ss_params.depthlin[0] = za;
	ss_params.depthlin[1] = zb;
	ss_params.depthlin[2] = clear_depth;
	ss_params.depthlin[3] = (float)h;

	/* The view rectangle, for the ndc -> view mapping, top-down as the AO
	 * textures are (ssao.inc); vkQuake's r_scene_vrect.  The vertical term
	 * takes -P5: GL's projection keeps view-up as NDC-up where Vulkan's
	 * flips it, and the ported shaders assume Vulkan's. */
	{
		GLint	vp[4];
		float	proj[16], vx, vtop, vw, vh;

		R_GetViewport (vp);
		GL_GetProjection (proj);
		vx = (float)vp[0];
		vw = (float)q_max (vp[2], 1);
		vh = (float)q_max (vp[3], 1);
		vtop = (float)h - (float)(vp[1] + vp[3]);
		ss_params.viewport[2] = 2.0f * ss_aow * scale / vw / proj[0];
		ss_params.viewport[3] = 2.0f * ss_aoh * scale / vh / -proj[5];
		ss_params.projection[0] = (-1.0f - (2.0f * vx + scale - 1) / vw) / proj[0];
		ss_params.projection[1] = (-1.0f - (2.0f * vtop + scale - 1) / vh) / -proj[5];
	}
	SS_Upload ();

	SS_BindTex (0, ss_world_tex);
	R_BindImageTexture (0, ss_pyramid, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG16F);
	R_UseProgram (ss_prep_prog);
	R_DispatchCompute ((ss_aow + 7) / 8, (ss_aoh + 7) / 8, 1);
	R_MemoryBarrier (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	SS_UnbindImages (1);
	SS_UnbindTex (1);
	R_UseProgram (0);
	ss_world_valid = true;
	ss_scenes++;
}

void R_SSAO_Apply (void)
{
	static const GLuint	zeros[SSAO_MISMATCH_MAX * SSAO_MISMATCH_MAX] = { 0 };
	int			quality, level;
	qboolean		cull, depthmask, blend, depthtest;

	if (!ss_world_valid || !SS_Active ())
		return;
	ss_world_valid = false;
	quality = (int) CLAMP (1, r_ssao.integer, 3);

	if (!SS_Blit (ss_scene_fbo))
		return;

	/* The tile tags accumulate with atomics, so start them clear.  At most
	 * a handful of texels: glClearTexImage is GL 4.4, this is not. */
	R_BindTextureForEdit (GL_TEXTURE_2D, ss_mismatch);
	R_TexSubImage2D (GL_TEXTURE_2D, ss_mismatch, 0, 0, 0, ss_mismatch_w, ss_mismatch_h,
			    GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);
	R_MemoryBarrier (GL_TEXTURE_UPDATE_BARRIER_BIT);

	/* mip: scene depth in, the whole pyramid and the tile tags out */
	SS_BindTex (0, ss_scene_tex);
	for (level = 0; level < SSAO_PYRAMID_LEVELS; level++)
		R_BindImageTexture (level, ss_pyramid, q_min (level, ss_levels - 1), GL_FALSE, 0,
				    level == 0 ? GL_READ_WRITE : GL_WRITE_ONLY, GL_RG16F);
	R_BindImageTexture (5, ss_mismatch, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
	R_UseProgram (ss_mip_prog);
	R_DispatchCompute ((ss_aow + 15) / 16, (ss_aoh + 15) / 16, 1);
	R_MemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	SS_UnbindImages (6);

	/* evaluate: AO and receiver edges */
	SS_BindTex (0, ss_pyramid);
	SS_BindTex (1, ss_hilbert);
	SS_BindTex (2, ss_mismatch);
	R_BindImageTexture (0, ss_ao, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
	R_BindImageTexture (1, ss_edges, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
	R_UseProgram (ss_eval_prog[quality - 1]);
	R_DispatchCompute ((ss_aow + 7) / 8, (ss_aoh + 7) / 8, 1);
	R_MemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	SS_UnbindImages (2);

	/* filter twice: ao -> filtered, then filtered -> ao with the final
	 * weighting (settings.z) */
	R_UseProgram (ss_filter_prog);
	SS_BindTex (1, ss_edges);
	ss_params.settings[2] = 0.0f;
	SS_Upload ();
	SS_BindTex (0, ss_ao);
	R_BindImageTexture (0, ss_filtered, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
	R_DispatchCompute ((ss_aow + 15) / 16, (ss_aoh + 7) / 8, 1);
	R_MemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	SS_UnbindImages (1);
	ss_params.settings[2] = 1.0f;
	SS_Upload ();
	SS_BindTex (0, ss_filtered);
	R_BindImageTexture (0, ss_ao, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R8);
	R_DispatchCompute ((ss_aow + 15) / 16, (ss_aoh + 7) / 8, 1);
	R_MemoryBarrier (GL_TEXTURE_FETCH_BARRIER_BIT);
	SS_UnbindImages (1);

	/* composite into the scene, world receivers only */
	ss_params.settings[0] = r_fog_start;
	ss_params.settings[2] = r_fog_density;
	ss_params.settings[3] = (float) CLAMP (0, r_ssao_debug.integer, 2);
	SS_Upload ();
	{
		const GLuint	composite[4] = { ss_world_tex, ss_scene_tex, ss_ao, ss_pyramid };
		R_BindTextures (SSAO_TEX_UNIT, 4, composite);
	}

	cull = R_GetCull ();
	blend = R_GetBlend ();
	depthtest = R_GetDepthTest ();
	depthmask = R_GetDepthMask ();
	R_SetCull (false);
	R_SetDepthTest (false);
	R_SetDepthMask (false);
	R_SetColorMask (true, true, true, false);	/* the scene's alpha is not ours */
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_UseProgram (ss_comp_prog);
	R_BindVertexArray (ss_vao);
	R_DrawArrays (GL_TRIANGLES, 0, 3);
	R_BindVertexArray (0);

	R_SetBlend (blend);
	R_SetColorMask (true, true, true, true);
	R_SetDepthMask (depthmask);
	R_SetDepthTest (depthtest);
	R_SetCull (cull);
	SS_UnbindTex (4);
	R_UseProgram (0);
}

#else	/* USE_GLES: no compute, no image load/store */

void R_SSAO_Shutdown (void) {}
qboolean R_SSAO_WantsSceneFBO (void) { return false; }
void R_SSAO_CaptureWorld (void) {}
void R_SSAO_Apply (void) {}
void R_SSAO_Status (void)
{
	Con_Printf ("[RENDERER] SSAO: r_ssao %d, no compute on the ES tier\n", r_ssao.integer);
}

#endif
