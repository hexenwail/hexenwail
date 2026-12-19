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
#include "gl_texbind.h"
#include "gl_texcreate.h"
#include "gl_uniforms.h"
#include "gl_sky.h"
#include "gl_texteff.h"
#include "gl_envmap.h"
#include "envmap.h"

/* Off by default, so the vanilla look is unchanged; 1 is a mask's authored
 * strength.  Archived like every other effect toggle. */
cvar_t	r_skychrome = {"r_skychrome", "0", CVAR_ARCHIVE};

static GLuint	envmap_fallback;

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
	GLuint	sky = Sky_EnvCubemap ();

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
		/* Per draw, not per frame: the mirror pass changes the view. */
		EnvMap_Basis (r_world_matrix, sky_box_rot, basis);
		R_SetAliasEnvmapU (alias_env.strength, basis);
	}
	else
		R_SetAliasEnvmapU (0.0f, NULL);
	alias_env_live = on;
}
