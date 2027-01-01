/* gl_envmap.c -- cubemap chrome on alias models (#31), GL and SDL_GPU
 *
 * gl_envmap.h has the design, envmap.h the pure maths.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "quakedef.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_postprocess.h"
#include "gl_fbo.h"
#include "gl_texbind.h"
#include "gl_texcreate.h"
#include "gl_uniforms.h"
#include "gl_sky.h"
#include "gl_texteff.h"
#include "gl_envmap.h"
#include "envmap.h"
#include "envmap_dyn.h"

/* Off by default, so the vanilla look is unchanged; 1 is a mask's authored
 * strength.  Archived like every other effect toggle. */
cvar_t	r_skychrome = {"r_skychrome", "0", CVAR_ARCHIVE};
/* Real-time dynamic cubemap reflections (#185), off by default so the static
 * skybox/fallback path stays pixel-identical unless opted into. */
cvar_t	r_envmap_dynamic = {"r_envmap_dynamic", "0", CVAR_ARCHIVE};
cvar_t	r_envmap_size = {"r_envmap_size", "128", CVAR_ARCHIVE};
cvar_t	r_envmap_faces = {"r_envmap_faces", "1", CVAR_ARCHIVE};

static GLuint	envmap_fallback;

/* Dynamic cubemap render target state (#185). */
static GLuint	envmap_dyn_fbo, envmap_dyn_cube, envmap_dyn_depth;
static int	envmap_dyn_size;
static GLenum	envmap_dyn_fmt;
static qboolean	envmap_dyn_failed;
static qboolean	envmap_dyn_valid;
static qboolean	envmap_dyn_ready;
static qboolean	envmap_capturing;
static int	envmap_dyn_nextface;
static vec3_t	envmap_dyn_lastorg;
static GLuint	envmap_prev_draw, envmap_prev_read;

static struct
{
	float	strength;	/* 0: this entity has none */
	GLuint	mask;
} alias_env;
/* The last flushed alias draw carried cubemap chrome, so the next one
 * without has to write the strength back to 0. */
static qboolean	alias_env_live;

void R_EnvMap_Init (void)
{
	Cvar_RegisterVariable (&r_skychrome);
	Cvar_RegisterVariable (&r_envmap_dynamic);
	Cvar_RegisterVariable (&r_envmap_size);
	Cvar_RegisterVariable (&r_envmap_faces);
}

static void EnvMap_DeleteDynamic (void)
{
	if (envmap_dyn_fbo)
	{
		R_DeleteFramebuffers (1, &envmap_dyn_fbo);
		envmap_dyn_fbo = 0;
	}
	if (envmap_dyn_cube)
	{
		R_DeleteTextures (1, &envmap_dyn_cube);
		envmap_dyn_cube = 0;
	}
	if (envmap_dyn_depth)
	{
		R_DeleteTextures (1, &envmap_dyn_depth);
		envmap_dyn_depth = 0;
	}
	envmap_dyn_size = 0;
	envmap_dyn_fmt = 0;
	envmap_dyn_valid = false;
	envmap_dyn_ready = false;
	envmap_dyn_nextface = 0;
}

void R_EnvMap_Shutdown (void)
{
	EnvMap_DeleteDynamic ();
	envmap_dyn_failed = false;	/* a vid_restart may bring another device */
	envmap_capturing = false;
}

void R_EnvMap_NewMap (void)
{
	envmap_dyn_valid = false;
	envmap_dyn_ready = false;
	envmap_dyn_nextface = 0;
}

qboolean R_EnvMap_Capturing (void)
{
	return envmap_capturing;
}

qboolean R_EnvMap_DynamicActive (void)
{
	return envmap_dyn_ready && !envmap_capturing && r_envmap_dynamic.integer != 0;
}

int R_EnvMap_DynamicSize (void)
{
	return envmap_dyn_size;
}

void R_EnvMap_DisableDynamic (void)
{
	envmap_dyn_ready = false;
	envmap_dyn_valid = false;
	envmap_dyn_nextface = 0;
}

static qboolean EnvMap_EnsureDynamic (int size, GLenum fmt)
{
	GLuint	prev_draw, prev_read;
	GLenum	status;

	if (envmap_dyn_fbo && size == envmap_dyn_size && fmt == envmap_dyn_fmt)
		return true;
	EnvMap_DeleteDynamic ();

	R_GenTextures (1, &envmap_dyn_cube);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, envmap_dyn_cube);
#ifdef USE_GLES
	{
		int	f;

		for (f = 0; f < 6; f++)
			R_TexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, envmap_dyn_cube, 0, fmt,
				      size, size, GL_RGBA,
				      fmt == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
	}
#else
	R_TexStorage2D (GL_TEXTURE_CUBE_MAP, envmap_dyn_cube, 1, fmt, size, size);
#endif
	R_TexSetFilter (GL_TEXTURE_CUBE_MAP, envmap_dyn_cube, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_CUBE_MAP, envmap_dyn_cube, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, 0);

	/* Depth and stencil: the classic sky stencils its faces (gl_sky.c). */
	R_GenTextures (1, &envmap_dyn_depth);
	R_BindTextureForEdit (GL_TEXTURE_2D, envmap_dyn_depth);
#ifdef USE_GLES
	R_TexImage2D (GL_TEXTURE_2D, envmap_dyn_depth, 0, GL_DEPTH24_STENCIL8,
		      size, size, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
#else
	R_TexStorage2D (GL_TEXTURE_2D, envmap_dyn_depth, 1, GL_DEPTH24_STENCIL8, size, size);
#endif
	R_TexSetFilter (GL_TEXTURE_2D, envmap_dyn_depth, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap (GL_TEXTURE_2D, envmap_dyn_depth, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_GenFramebuffers (1, &envmap_dyn_fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, envmap_dyn_fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_CUBE_MAP_POSITIVE_X, envmap_dyn_cube, 0);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
				GL_TEXTURE_2D, envmap_dyn_depth, 0);
	status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev_read);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("r_envmap_dynamic: %dx%d cubemap target incomplete (0x%x), off until vid_restart\n",
			    size, size, status);
		EnvMap_DeleteDynamic ();
		envmap_dyn_failed = true;
		return false;
	}
	envmap_dyn_size = size;
	envmap_dyn_fmt = fmt;
	return true;
}

qboolean R_EnvMap_BeginDynamic (const float probe_org[3], int faces_out[6],
				int *num_faces, int *size_out)
{
	int	size, n, next;
	GLenum	fmt;

	if (!r_envmap_dynamic.integer || envmap_dyn_failed)
	{
		R_EnvMap_DisableDynamic ();
		return false;
	}
	size = EnvMap_DynClampSize (r_envmap_size.integer, gl_hardware_max_size);
	fmt = (r_hdr.integer && gl_renderer_caps.float_color_buffer) ? GL_RGBA16F : GL_RGBA8;
	if (!EnvMap_EnsureDynamic (size, fmt))
		return false;

	n = EnvMap_DynSchedule (envmap_dyn_valid, envmap_dyn_lastorg, probe_org,
				envmap_dyn_nextface, r_envmap_faces.integer, faces_out, &next);
	envmap_prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	envmap_prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer (GL_FRAMEBUFFER, envmap_dyn_fbo);
	envmap_capturing = true;
	envmap_dyn_nextface = next;
	*num_faces = n;
	*size_out = envmap_dyn_size;
	return true;
}

void R_EnvMap_BindFace (int face)
{
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, envmap_dyn_cube, 0);
	R_SetViewport (0, 0, envmap_dyn_size, envmap_dyn_size);
	R_SetDepthMask (true);
	R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
			(have_stencil ? GL_STENCIL_BUFFER_BIT : 0));
}

void R_EnvMap_EndDynamic (const float probe_org[3])
{
	envmap_capturing = false;
	envmap_dyn_valid = true;
	envmap_dyn_ready = true;
	VectorCopy (probe_org, envmap_dyn_lastorg);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, envmap_prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, envmap_prev_read);
}

void R_EnvMap_InitProgram (GLuint program)
{
	GLint	loc;

	if (!program)
		return;
	loc = R_ProgramSamplerLoc (program, "u_envmap");
	R_ProgramSamplerUnit (program, loc, "u_envmap", ENVMAP_TMU);
}

/* Eight texels a face is plenty for a gradient the bilinear filter blends. */
#define	ENVMAP_FALLBACK_SIZE	8

void R_EnvMap_CreateFallback (void)
{
	/* The cube's y is world up (ssky_cube_vert's swizzle).  Zenith, horizon
	 * and ground, a dull overcast: bright enough to read as a reflection on
	 * a skin, never as a light source. */
	static const float	zenith[3] = { 0.47f, 0.52f, 0.62f };
	static const float	horizon[3] = { 0.33f, 0.33f, 0.36f };
	static const float	ground[3] = { 0.11f, 0.10f, 0.09f };
	byte	face[ENVMAP_FALLBACK_SIZE * ENVMAP_FALLBACK_SIZE * 4];
	int	f, i, j, k;

	if (envmap_fallback)
		return;
	R_GenTextures (1, &envmap_fallback);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, envmap_fallback);
	for (f = 0; f < 6; f++)
	{
		for (j = 0; j < ENVMAP_FALLBACK_SIZE; j++)
		{
			/* GL's face layout: +Y is all sky, -Y all ground, and on
			 * the four sides the direction's y is -t. */
			float	t = 2.0f * (j + 0.5f) / ENVMAP_FALLBACK_SIZE - 1.0f;
			float	y = f == 2 ? 1.0f : f == 3 ? -1.0f : -t;

			for (i = 0; i < ENVMAP_FALLBACK_SIZE; i++)
			{
				byte	*p = face + (j * ENVMAP_FALLBACK_SIZE + i) * 4;

				for (k = 0; k < 3; k++)
				{
					float	c = y >= 0.0f ? horizon[k] + (zenith[k] - horizon[k]) * y
							      : horizon[k] + (ground[k] - horizon[k]) * -y;
					p[k] = (byte)(c * 255.0f + 0.5f);
				}
				p[3] = 255;
			}
		}
		R_TexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, envmap_fallback, 0, GL_RGBA8,
			      ENVMAP_FALLBACK_SIZE, ENVMAP_FALLBACK_SIZE, GL_RGBA, GL_UNSIGNED_BYTE, face);
	}
	R_TexSetFilter (GL_TEXTURE_CUBE_MAP, envmap_fallback, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_CUBE_MAP, envmap_fallback, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP, 0);
}

void R_EnvMap_DeleteFallback (void)
{
	if (envmap_fallback)
	{
		R_DeleteTextures (1, &envmap_fallback);
		envmap_fallback = 0;
	}
}

GLuint R_EnvMap_Cube (void)
{
	GLuint	sky;

	if (R_EnvMap_DynamicActive () && envmap_dyn_cube)
		return envmap_dyn_cube;
	sky = Sky_EnvCubemap ();
	return sky ? sky : envmap_fallback;
}

qboolean R_EnvMap_Wanted (const qmodel_t *m, int pimpflags)
{
	if (!m || m->type != mod_alias)
		return false;
	return EnvMap_Strength (r_skychrome.value, m->envmap_skin, (pimpflags & XF_ENVMAP) != 0) > 0.0f;
}

qboolean R_EnvMap_SetAlias (qboolean pimp_granted, GLuint mask, GLuint gloss, qboolean orm)
{
	float	s = EnvMap_Strength (r_skychrome.value, mask != 0, pimp_granted);

	alias_env.strength = 0.0f;
	alias_env.mask = 0;
	if (!(s > 0.0f))
		return false;
	alias_env.strength = s;
	/* A pimp grant has no _reflect of its own: the skin's legacy gloss
	 * says where it is shiny, else all of it is.  Not an ORM, whose
	 * channels are occlusion, roughness and metal, not a mask. */
	if (mask)
		alias_env.mask = mask;
	else if (gloss && !orm)
		alias_env.mask = gloss;
	else
		alias_env.mask = gl_solid_white_texture;
	if (r_texeff_live)
		R_TextEff_ClearAliasChrome ();
	return true;
}

void R_EnvMap_ClearAlias (void)
{
	alias_env.strength = 0.0f;
	alias_env.mask = 0;
}

qboolean R_EnvMap_AliasOn (void)
{
	return alias_env.strength > 0.0f;
}

void R_EnvMap_BindAlias (void)
{
	qboolean	on = alias_env.strength > 0.0f;
	float		basis[16];

	/* The TextEff programs declare the cube whether or not this entity
	 * reflects: keep a complete one on its unit while any of them can
	 * draw, so no driver samples an empty unit.  Folded by the bind
	 * shadow after the first. */
	if (on || r_texeff_live)
		R_BindTextureTarget (ENVMAP_TMU, GL_TEXTURE_CUBE_MAP, R_EnvMap_Cube ());
	if (!on && !alias_env_live)
		return;
	if (on)
	{
		R_BindTextureSlot (TEXEFF_SHINY_TMU, alias_env.mask);
		/* Per draw, not per frame: the mirror pass changes the view.
		 * Dynamic scene captures stay locked to world axes (yaw 0), not
		 * the skybox's wind rotation. */
		EnvMap_Basis (r_world_matrix, R_EnvMap_DynamicActive () ? 0.0f : sky_box_rot, basis);
		R_SetAliasEnvmapU (alias_env.strength, basis);
	}
	else
		R_SetAliasEnvmapU (0.0f, NULL);
	alias_env_live = on;
}
