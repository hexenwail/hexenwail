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
#include "waterripple.h"

/* Off by default, so the vanilla look is unchanged.  The preset table is
 * WaterReflect_Quality's. */
cvar_t		r_water_planar = {"r_water_planar", "0", CVAR_ARCHIVE};
/* Refraction (#1304 W2), off by default: it changes how translucent water
 * looks.  FTEQW's r_waterstyle 2 and 3, DarkPlaces' r_water; the strength
 * is DarkPlaces' r_water_refractdistort, a fraction of the screen, and
 * rides gl_waterwarp_amount as the reflection's ripple does. */
cvar_t		r_water_refract = {"r_water_refract", "0", CVAR_ARCHIVE};
cvar_t		r_water_refractdistort = {"r_water_refractdistort", "0.01", CVAR_ARCHIVE};
/* Water ripple map (#1304 W3): particles entering water disturb a tileable
 * 128x128 2D wave heightfield, perturbing reflections, refractions, and
 * surface highlights.  Off by default so the vanilla look is unchanged. */
cvar_t		r_water_ripples = {"r_water_ripples", "0", CVAR_ARCHIVE};
cvar_t		r_water_ripples_damping = {"r_water_ripples_damping", "0.975", CVAR_ARCHIVE};

static waterripple_sim_t	wr_ripple_sim;
static byte			wr_ripple_rgba[WATERRIPPLE_CELLS * 4];
static GLuint			wr_ripple_tex;
static qboolean			wr_ripple_dirty;
static const qmodel_t		*wr_ripple_world;
static int			wr_ripple_drops_frame;

static void WR_RippleDelete (void)
{
	if (wr_ripple_tex)
	{
		R_DeleteTextures (1, &wr_ripple_tex);
		wr_ripple_tex = 0;
	}
	WaterRipple_Reset (&wr_ripple_sim);
	wr_ripple_dirty = false;
	wr_ripple_world = NULL;
	wr_ripple_drops_frame = 0;
}

static void WR_RippleBeginFrame (void)
{
	float	strength = WaterRipple_ClampStrength (r_water_ripples.value);
	float	dt;
	int	steps;

	wr_ripple_drops_frame = 0;
	if (strength <= 0.0f)
	{
		if (wr_ripple_tex)
			WR_RippleDelete ();
		return;
	}

	if (cl.worldmodel != wr_ripple_world)
	{
		WaterRipple_Reset (&wr_ripple_sim);
		wr_ripple_world = cl.worldmodel;
		wr_ripple_dirty = true;
	}

	dt = (float)(cl.time - cl.oldtime);
	steps = WaterRipple_Advance (&wr_ripple_sim, dt, r_water_ripples_damping.value);

	if (!wr_ripple_tex)
	{
		WaterRipple_EncodeRGBA8 (&wr_ripple_sim, wr_ripple_rgba, 1.5f);
		R_GenTextures (1, &wr_ripple_tex);
		R_BindTextureForEdit (GL_TEXTURE_2D, wr_ripple_tex);
		R_TexImage2D (GL_TEXTURE_2D, wr_ripple_tex, 0, GL_RGBA8,
			      WATERRIPPLE_SIZE, WATERRIPPLE_SIZE,
			      GL_RGBA, GL_UNSIGNED_BYTE, wr_ripple_rgba);
		R_TexSetFilter (GL_TEXTURE_2D, wr_ripple_tex, GL_LINEAR, GL_LINEAR);
		R_TexSetWrap (GL_TEXTURE_2D, wr_ripple_tex, GL_REPEAT);
		wr_ripple_dirty = false;
	}
	else if (steps > 0 || wr_ripple_dirty)
	{
		WaterRipple_EncodeRGBA8 (&wr_ripple_sim, wr_ripple_rgba, 1.5f);
		R_BindTextureForEdit (GL_TEXTURE_2D, wr_ripple_tex);
		R_TexSubImage2D (GL_TEXTURE_2D, wr_ripple_tex, 0, 0, 0,
				 WATERRIPPLE_SIZE, WATERRIPPLE_SIZE,
				 GL_RGBA, GL_UNSIGNED_BYTE, wr_ripple_rgba);
		wr_ripple_dirty = false;
	}
}

static void R_WaterRipple_Drop_f (void)
{
	float	x = r_origin[0];
	float	y = r_origin[1];
	float	strength = 0.85f;
	float	radius = 4.0f;

	if (Cmd_Argc () >= 3)
	{
		x = (float)atof (Cmd_Argv (1));
		y = (float)atof (Cmd_Argv (2));
	}
	if (Cmd_Argc () >= 4)
		strength = (float)atof (Cmd_Argv (3));
	if (Cmd_Argc () >= 5)
		radius = (float)atof (Cmd_Argv (4));

	WaterRipple_Drop (&wr_ripple_sim, x, y, radius, strength);
	wr_ripple_dirty = true;
}

static GLuint	wr_fbo, wr_color, wr_depth;
static int	wr_w, wr_h;
/* The target's columns this frame, 2 with a refraction, each wr_colw wide. */
static int	wr_cols = 1, wr_colw;
static GLenum	wr_fmt;
/* A target the driver would not complete stays off until the context is
 * made again, instead of failing, and saying so, every frame. */
static qboolean	wr_failed;

/* This frame's choice, and whether its reflection was rendered. */
static const mplane_t	*wr_plane;
static float		wr_height, wr_scale;
static qboolean		wr_ready;
/* The refraction: whether the chosen plane has a translucent face, and the
 * eye's height over it, from Choose; the pass in progress; rendered this
 * frame; and the faces R_DrawWaterSurfaces is drawing through it. */
static qboolean		wr_translucent, wr_refract_pass, wr_refract_ready, wr_refract_draw;
static float		wr_eyeheight;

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
	Cvar_RegisterVariable (&r_water_refract);
	Cvar_RegisterVariable (&r_water_refractdistort);
	Cvar_RegisterVariable (&r_water_ripples);
	Cvar_RegisterVariable (&r_water_ripples_damping);
	Cmd_AddCommand ("r_water_ripple_drop", R_WaterRipple_Drop_f);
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
	WR_RippleDelete ();
	wr_failed = false;	/* a vid_restart may bring another device */
	wr_ready = false;
	wr_plane = NULL;
	wr_refract_pass = wr_refract_ready = wr_refract_draw = false;
	wr_cols = 1;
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
	wr_refract_pass = wr_refract_ready = wr_refract_draw = false;
	wr_cols = 1;
	WR_RippleBeginFrame ();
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
	struct { const mplane_t *plane; float h, score; qboolean translucent; } cand[16];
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
				cand[k].translucent = false;
				ncand++;
			}
			cand[k].score += score;
			if (!cand[k].translucent && R_LiquidDrawAlpha (t) < 1.0f)
				cand[k].translucent = true;
		}
	}
	for (k = 0; k < ncand; k++)
		if (best < 0 || cand[k].score > cand[best].score)
			best = k;
	if (best < 0)
		return false;
	wr_plane = cand[best].plane;
	wr_height = cand[best].h;
	wr_translucent = cand[best].translucent;
	wr_eyeheight = eye[2] - wr_height;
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

/* Immutable storage, as gl_ssao.c's targets: no client format or type to
 * name, which the Windows GL 1.1 headers lack for D24S8.  Not on the ES
 * tier, where glTexStorage2D_fp is a no-op stub (gl_func.h): the textures
 * got no storage at all, the target was incomplete (0x8cd6) and planar
 * water was off on GLES and WebGL2.  ES 3.0 names both formats. */
static void WR_Storage (GLuint tex, GLenum fmt, int w, int h)
{
#ifdef USE_GLES
	if (fmt == GL_DEPTH24_STENCIL8)
		R_TexImage2D (GL_TEXTURE_2D, tex, 0, fmt, w, h, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
	else
		R_TexImage2D (GL_TEXTURE_2D, tex, 0, fmt, w, h, GL_RGBA,
			      fmt == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
#else
	R_TexStorage2D (GL_TEXTURE_2D, tex, 1, fmt, w, h);
#endif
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
	WR_Storage (wr_color, fmt, w, h);
	R_TexSetFilter (GL_TEXTURE_2D, wr_color, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap (GL_TEXTURE_2D, wr_color, GL_CLAMP_TO_EDGE);
	/* Depth and stencil: the classic sky stencils its faces (gl_sky.c). */
	R_GenTextures (1, &wr_depth);
	R_BindTextureForEdit (GL_TEXTURE_2D, wr_depth);
	WR_Storage (wr_depth, GL_DEPTH24_STENCIL8, w, h);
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
	wr_cols = WaterReflect_RefractWanted (r_water_refract.value, wr_translucent, wr_eyeheight,
					      tw, gl_hardware_max_size) ? 2 : 1;
	if (!WR_EnsureTarget (tw * wr_cols, th, fmt))
	{
		wr_cols = 1;
		return false;
	}
	wr_colw = tw;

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
	wr_refract_ready = wr_refract_pass;
	wr_refract_pass = false;
}

qboolean R_WaterReflect_WantRefraction (void)
{
	return r_waterpass && !wr_refract_pass && wr_cols == 2;
}

void R_WaterReflect_BeginRefraction (void)
{
	qmodel_t	*m = cl.worldmodel;
	int		i;

	for (i = 0; i < m->numtextures; i++)
		if (m->textures[i])
			m->textures[i]->texturechain = NULL;
	wr_refract_pass = true;
}

qboolean R_WaterReflect_RefractPass (void)
{
	return r_waterpass && wr_refract_pass;
}

void R_WaterReflect_Viewport (int x, int y, int w, int h)
{
	const int	rect[4] = {x, y, w, h};
	int		out[4];

	WaterReflect_AtlasRect (rect, wr_scale, wr_colw, wr_h, wr_refract_pass ? 1 : 0, out);
	R_SetViewport (out[0], out[1], out[2], out[3]);
}

void R_WaterReflect_Oblique (void)
{
	float	proj[16], c[4];
	int	ok;

	/* A plane wholly behind the mirrored view leaves the projection as it
	 * was: nothing above the water is in view, so nothing can be wrong.
	 * The refraction keeps what is under the water, from a unit above it. */
	if (wr_refract_pass)
		ok = WaterReflect_EyePlaneBelow (r_world_matrix, wr_height + WATERREFLECT_CLIP_BIAS, c);
	else
		ok = WaterReflect_EyePlane (r_world_matrix, wr_height - WATERREFLECT_CLIP_BIAS, c);
	if (!ok)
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

qboolean R_WaterReflect_RefractReady (void)
{
	return wr_refract_ready && !r_waterpass && !mirror;
}

qboolean R_WaterReflect_Refracts (const msurface_t *fa)
{
	return R_WaterReflect_RefractReady () && fa->plane == wr_plane &&
	       WR_WorldFace (fa) && WR_Water (fa->texinfo->texture);
}

void R_WaterReflect_RefractDraw (qboolean on)
{
	wr_refract_draw = on;
}

qboolean R_WaterReflect_Surface (const msurface_t *fa)
{
	float	phase, distort;

	if (!wr_ready || r_waterpass || !wr_plane || fa->plane != wr_plane ||
	    !WR_WorldFace (fa) || !WR_Water (fa->texinfo->texture))
		return false;
	R_BindTextureSlot (TEXEFF_RUSTY_TMU, wr_color);
	/* EmitWaterPolys' own wtime, wrapped: the shader only takes its sine. */
	phase = (float)fmod (realtime * R_WaterWarpSpeed (), 2.0 * M_PI);
	/* A few thousandths of the screen at the stock warp: enough to ripple,
	 * not enough to tear the image off the shore. */
	R_SetWaterReflectU (wr_scale, r_origin[2] - wr_height, 0.004f * R_WaterWarpAmount (), phase);
	/* Every face on the plane reads its reflection out of the first of
	 * two columns; only a face R_DrawRefractingLiquids draws shows the
	 * second. */
	distort = r_water_refractdistort.value;
	distort = distort > 0.0f ? (distort < 0.1f ? distort : 0.1f) : 0.0f;	/* NaN too */
	R_SetWaterRefractU ((wr_refract_draw && wr_refract_ready) ? 1.0f : 0.0f,
			    distort * R_WaterWarpAmount (), wr_cols == 2 ? 2.0f : 0.0f);
	return true;
}

void R_WaterReflect_Release (void)
{
	R_SetWaterReflectU (0.0f, 0.0f, 0.0f, 0.0f);
	R_SetWaterRefractU (0.0f, 0.0f, 0.0f);
}

qboolean R_WaterRipple_Active (void)
{
	return WaterRipple_ClampStrength (r_water_ripples.value) > 0.0f;
}

void R_WaterRipple_ParticleImpact (const vec3_t org, float strength)
{
	if (!R_WaterRipple_Active ())
		return;
	if (wr_ripple_drops_frame >= WATERRIPPLE_MAX_DROPS_FRAME)
		return;
	WaterRipple_Drop (&wr_ripple_sim, org[0], org[1], 2.5f, strength);
	wr_ripple_dirty = true;
	wr_ripple_drops_frame++;
}

qboolean R_WaterRipple_Surface (const msurface_t *fa)
{
	float	strength = WaterRipple_ClampStrength (r_water_ripples.value);

	if (strength <= 0.0f || !wr_ripple_tex || !wr_ripple_sim.active ||
	    r_waterpass || !fa || !fa->texinfo || !fa->texinfo->texture ||
	    !WR_Water (fa->texinfo->texture))
		return false;

	R_BindTextureSlot (3, wr_ripple_tex);
	R_SetWaterRippleU (0.015f * strength,
			   1.0f / WATERRIPPLE_WORLD_SPAN,
			   2.5f * strength,
			   0.14f * strength);
	return true;
}

void R_WaterRipple_Release (void)
{
	R_BindTextureSlot (3, gl_flat_normal_texture);
	R_SetWaterRippleU (0.0f, 0.0f, 0.0f, 0.0f);
}
