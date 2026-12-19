/* gl_waterreflect.c -- planar water reflections (#30), GL and SDL_GPU
 *
 * gl_waterreflect.h has the frame's order, waterreflect.h the maths.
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
#include "gl_matrix.h"
#include "gl_fbo.h"
#include "gl_texbind.h"
#include "gl_texcreate.h"
#include "gl_uniforms.h"
#include "gl_texteff.h"
#include "bsp_liquid.h"
#include "gl_waterreflect.h"
#include "waterreflect.h"

/* Off by default, so the vanilla look is unchanged.  The preset table is
 * WaterReflect_Quality's. */
cvar_t		r_water_planar = {"r_water_planar", "0", CVAR_ARCHIVE};

static GLuint	wr_fbo, wr_color, wr_depth;
static int	wr_w, wr_h;
static GLenum	wr_fmt;
/* A target the driver would not complete stays off until the context is
 * made again, instead of failing, and saying so, every frame. */
static qboolean	wr_failed;

/* This frame's choice, and whether its reflection was rendered. */
static const mplane_t	*wr_plane;
static float		wr_height, wr_scale;
static qboolean		wr_ready;

static GLuint	wr_prev_draw, wr_prev_read;

/* The view's pending chains while the mirrored pass runs: the surfaces in
 * chain order, and how many each texture had. */
static msurface_t	**wr_stash;
static int		wr_stash_n, wr_stash_cap;
static int		*wr_stash_count;
static int		wr_stash_textures;

void R_WaterReflect_Init (void)
{
	Cvar_RegisterVariable (&r_water_planar);
}

static void WR_DeleteTarget (void)
{
	if (wr_fbo)
	{
		R_DeleteFramebuffers (1, &wr_fbo);
		wr_fbo = 0;
	}
	if (wr_color)
	{
		R_DeleteTextures (1, &wr_color);
		wr_color = 0;
	}
	if (wr_depth)
	{
		R_DeleteTextures (1, &wr_depth);
		wr_depth = 0;
	}
	wr_w = wr_h = 0;
	wr_fmt = 0;
}

void R_WaterReflect_Shutdown (void)
{
	WR_DeleteTarget ();
	wr_failed = false;	/* a vid_restart may bring another device */
	wr_ready = false;
	wr_plane = NULL;
	free (wr_stash);
	free (wr_stash_count);
	wr_stash = NULL;
	wr_stash_count = NULL;
	wr_stash_n = wr_stash_cap = wr_stash_textures = 0;
}

void R_WaterReflect_BeginFrame (void)
{
	wr_ready = false;
	wr_plane = NULL;
}

/* Water, not lava, slime or a teleporter: the liquid's leaf says so, or for
 * a texture no liquid leaf touches, its name (bsp_liquid.h's rule). */
static qboolean WR_Water (const texture_t *t)
{
	if (t->content_class == CONTENTS_WATER)
		return true;
	return t->content_class == 0 && t->name[0] == '*' && Mod_HasWaterSubstring (t);
}

/* The world's own faces.  A brush entity's water shares the BSP's planes but
 * not its place, so the same mplane_t can sit anywhere once the entity
 * moves. */
static qboolean WR_WorldFace (const msurface_t *s)
{
	const qmodel_t	*m = cl.worldmodel;
	ptrdiff_t	i = s - m->surfaces;

	return i >= m->firstmodelsurface && i < m->firstmodelsurface + m->nummodelsurfaces;
}

qboolean R_WaterReflect_Choose (const float eye[3], float *height, float *scale, int *entities)
{
	struct { const mplane_t *plane; float h, score; } cand[16];
	qmodel_t	*m = cl.worldmodel;
	int		ncand = 0, best = -1, i, k;

	wr_plane = NULL;
	if (!m || wr_failed || !WaterReflect_Quality (r_water_planar.value, scale, entities))
		return false;
	for (i = 0; i < m->numtextures; i++)
	{
		texture_t	*t = m->textures[i];
		msurface_t	*s;

		if (!t || !t->texturechain || !WR_Water (t))
			continue;
		for (s = t->texturechain; s; s = s->texturechain)
		{
			const glpoly_t	*p;
			float		score = 0;

			if (!(s->flags & SURF_DRAWTURB) || !WR_WorldFace (s) ||
			    fabsf (s->plane->normal[2]) < WATERREFLECT_MIN_NZ)
				continue;
			for (p = s->polys; p; p = p->next)
				score += WaterReflect_PolyScore (p->verts[0], p->numverts, VERTEXSIZE, eye);
			if (!(score > 0))
				continue;
			for (k = 0; k < ncand && cand[k].plane != s->plane; k++)
				;
			if (k == ncand)
			{
				if (ncand == (int)(sizeof(cand) / sizeof(cand[0])))
					continue;
				cand[k].plane = s->plane;
				cand[k].h = s->plane->dist / s->plane->normal[2];
				cand[k].score = 0;
				ncand++;
			}
			cand[k].score += score;
		}
	}
	for (k = 0; k < ncand; k++)
		if (best < 0 || cand[k].score > cand[best].score)
			best = k;
	if (best < 0)
		return false;
	wr_plane = cand[best].plane;
	wr_height = cand[best].h;
	wr_scale = *scale;
	*height = wr_height;
	return true;
}

void R_WaterReflect_Stash (void)
{
	qmodel_t	*m = cl.worldmodel;
	msurface_t	*s;
	int		i;

	wr_stash_n = 0;
	wr_stash_textures = 0;
	if (!m)
		return;
	wr_stash_count = (int *) realloc (wr_stash_count, m->numtextures * sizeof(int));
	if (!wr_stash_count)
		Sys_Error ("%s: out of memory", __thisfunc__);
	wr_stash_textures = m->numtextures;
	for (i = 0; i < m->numtextures; i++)
	{
		texture_t	*t = m->textures[i];

		wr_stash_count[i] = 0;
		if (!t)
			continue;
		for (s = t->texturechain; s; s = s->texturechain)
		{
			if (wr_stash_n == wr_stash_cap)
			{
				wr_stash_cap = wr_stash_cap ? wr_stash_cap * 2 : 256;
				wr_stash = (msurface_t **) realloc (wr_stash, wr_stash_cap * sizeof(*wr_stash));
				if (!wr_stash)
					Sys_Error ("%s: out of memory", __thisfunc__);
			}
			wr_stash[wr_stash_n++] = s;
			wr_stash_count[i]++;
		}
		t->texturechain = NULL;
	}
}

void R_WaterReflect_Unstash (void)
{
	qmodel_t	*m = cl.worldmodel;
	int		i, j, first = 0;

	if (!m || m->numtextures != wr_stash_textures)
		return;
	for (i = 0; i < m->numtextures; i++)
	{
		texture_t	*t = m->textures[i];

		if (!t)
			continue;
		/* Whatever the mirrored pass left on a chain is its own and
		 * already drawn, or not wanted in a reflection: dropped. */
		t->texturechain = NULL;
		for (j = first + wr_stash_count[i] - 1; j >= first; j--)
		{
			wr_stash[j]->texturechain = t->texturechain;
			t->texturechain = wr_stash[j];
		}
		first += wr_stash_count[i];
	}
	wr_stash_n = 0;
}

static qboolean WR_EnsureTarget (int w, int h, GLenum fmt)
{
	GLuint	prev_draw, prev_read;
	GLenum	status;

	if (wr_fbo && w == wr_w && h == wr_h && fmt == wr_fmt)
		return true;
	WR_DeleteTarget ();

	R_GenTextures (1, &wr_color);
	R_BindTextureForEdit (GL_TEXTURE_2D, wr_color);
	/* Immutable storage, as gl_ssao.c's targets: no client format or
	 * type to name, which the Windows GL 1.1 headers lack for D24S8. */
	R_TexStorage2D (GL_TEXTURE_2D, wr_color, 1, fmt, w, h);
	R_TexSetFilter (GL_TEXTURE_2D, wr_color, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_2D, wr_color, GL_CLAMP_TO_EDGE);
	/* Depth and stencil: the classic sky stencils its faces (gl_sky.c). */
	R_GenTextures (1, &wr_depth);
	R_BindTextureForEdit (GL_TEXTURE_2D, wr_depth);
	R_TexStorage2D (GL_TEXTURE_2D, wr_depth, 1, GL_DEPTH24_STENCIL8, w, h);
	R_TexSetFilter (GL_TEXTURE_2D, wr_depth, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap (GL_TEXTURE_2D, wr_depth, GL_CLAMP_TO_EDGE);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);

	prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_GenFramebuffers (1, &wr_fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, wr_fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, wr_color, 0);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, wr_depth, 0);
	status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev_read);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("r_water_planar: %dx%d reflection target incomplete (0x%x), off until vid_restart\n",
			    w, h, status);
		WR_DeleteTarget ();
		wr_failed = true;
		return false;
	}
	wr_w = w;
	wr_h = h;
	wr_fmt = fmt;
	return true;
}

qboolean R_WaterReflect_Begin (void)
{
	int	fw, fh, tw, th;
	GLenum	fmt;

	/* The framebuffer the view draws into: the scene target when
	 * post-processing has one, else the window's. */
	if (!GL_PostProcess_GetSceneSize (&fw, &fh))
	{
		fw = glx + glwidth;
		fh = gly + glheight;
	}
	WaterReflect_TargetSize (fw, fh, wr_scale, &tw, &th);
	/* The scene's own range, so an HDR highlight reflects as bright. */
	fmt = (r_hdr.integer && gl_renderer_caps.float_color_buffer) ? GL_RGBA16F : GL_RGBA8;
	if (!WR_EnsureTarget (tw, th, fmt))
		return false;

	wr_prev_draw = R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING);
	wr_prev_read = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);
	R_BindFramebuffer (GL_FRAMEBUFFER, wr_fbo);
	R_SetViewport (0, 0, tw, th);
	R_SetDepthMask (true);
	R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (have_stencil ? GL_STENCIL_BUFFER_BIT : 0));
	r_waterpass = true;
	return true;
}

void R_WaterReflect_End (void)
{
	r_waterpass = false;
	R_BindFramebuffer (GL_DRAW_FRAMEBUFFER, wr_prev_draw);
	R_BindFramebuffer (GL_READ_FRAMEBUFFER, wr_prev_read);
	wr_ready = true;
}

void R_WaterReflect_Viewport (int x, int y, int w, int h)
{
	const int	rect[4] = {x, y, w, h};
	int		out[4];

	WaterReflect_ScaleRect (rect, wr_scale, wr_w, wr_h, out);
	R_SetViewport (out[0], out[1], out[2], out[3]);
}

void R_WaterReflect_Oblique (void)
{
	float	proj[16], c[4];

	/* A plane wholly behind the mirrored view leaves the projection as it
	 * was: nothing above the water is in view, so nothing can be wrong. */
	if (!WaterReflect_EyePlane (r_world_matrix, wr_height - WATERREFLECT_CLIP_BIAS, c))
		return;
	GL_GetProjection (proj);
	if (!WaterReflect_Oblique (proj, c, gl_clipcontrol_able))
		return;
	GL_MatrixMode (GL_MAT_PROJECTION);
	GL_LoadMatrixf (proj);
	GL_MatrixMode (GL_MAT_MODELVIEW);
}

qboolean R_WaterReflect_Hidden (const msurface_t *fa)
{
	return r_waterpass && fa->plane == wr_plane;
}

qboolean R_WaterReflect_Surface (const msurface_t *fa)
{
	float	phase;

	if (!wr_ready || r_waterpass || !wr_plane || fa->plane != wr_plane ||
	    !WR_WorldFace (fa) || !WR_Water (fa->texinfo->texture))
		return false;
	R_BindTextureSlot (TEXEFF_RUSTY_TMU, wr_color);
	/* EmitWaterPolys' own wtime, wrapped: the shader only takes its sine. */
	phase = (float)fmod (realtime * R_WaterWarpSpeed (), 2.0 * M_PI);
	/* A few thousandths of the screen at the stock warp: enough to ripple,
	 * not enough to tear the image off the shore. */
	R_SetWaterReflectU (wr_scale, r_origin[2] - wr_height, 0.004f * R_WaterWarpAmount (), phase);
	return true;
}

void R_WaterReflect_Release (void)
{
	R_SetWaterReflectU (0.0f, 0.0f, 0.0f, 0.0f);
}
