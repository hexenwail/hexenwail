/* gl_coronas.c -- r_coronas, flares on realtime and dynamic lights (#1304 L6)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * FTEQW's coronas (engine/gl/gl_rlight.c R_RenderDlights, cvars in
 * engine/client/renderer.c): a camera-facing flare at each light, its colour
 * the light's times its corona and its lightstyle, its radius the light's
 * reach times its corona size, additive and drawn over everything, faded out
 * inside r_coronas_mindist + r_coronas_fadedist so it never meets the near
 * plane.  r_coronas multiplies in as FTEQW's does, so it is an intensity as
 * well as a switch.
 *
 * Which lights: the map's realtime lights while r_rtworld shades the world
 * (gl_rtlights.c; each carries its corona from the parser, r_rtlights.h), in
 * the view's PVS and frustum, style not off; and every live dynamic light
 * but the player's own, at FTEQW's dlight corona 0.25 and size 0.35.  A
 * dynamic light on top of a map light's flare (a wall torch is both) draws
 * no second one.
 *
 * Sample a small patch of the opaque depth snapshot around the projected
 * source in the vertex stage. The fraction visible scales the whole flare:
 * it dims as it passes behind a pillar. No readback, frame of lag or
 * per-fragment depth work. Where a snapshot is unavailable (notably
 * multisampled SDL_GPU), use FTEQW's world hull trace instead.
 *
 * WEBSOFT does not compile this file; gl_rlight.c's flashblend bubbles step
 * aside for it through R_Coronas_Active.
 */

#include "quakedef.h"
#include "gl_pipeline.h"
#include "gl_shader.h"
#include "gl_vbo.h"
#include "gl_matrix.h"
#include "gl_texbind.h"
#include "gl_uniforms.h"
#include "gl_postprocess.h"
#include "gl_coronas.h"
#include "gl_corona_math.h"
#include "r_rtlights.h"

/* FTEQW's names and defaults (renderer.c), but for r_coronas_occlusion:
 * FTEQW's 1-4 pick among its own methods, and here 1 is the one above. */
static cvar_t	r_coronas = {"r_coronas", "0", CVAR_ARCHIVE};
static cvar_t	r_coronas_intensity = {"r_coronas_intensity", "1", CVAR_ARCHIVE};
static cvar_t	r_coronas_occlusion = {"r_coronas_occlusion", "1", CVAR_ARCHIVE};
static cvar_t	r_coronas_mindist = {"r_coronas_mindist", "128", CVAR_ARCHIVE};
static cvar_t	r_coronas_fadedist = {"r_coronas_fadedist", "256", CVAR_ARCHIVE};

float Fog_GlowVisibility (float distance, const vec3_t offset);

/* Submitted, not necessarily visible: depth-tested coverage stays on the GPU. */
static struct {
	int	maplights, dlights;
	int	style, pvs, frustum, too_close, faded, traced, fogged, empty, same;
	const char *occlusion;
} cor_stat;

static const rtlight_t	*cor_mapflares[RTL_MAX_LIGHTS];

qboolean R_Coronas_Active (void)
{
	return r_coronas.value > 0.0f && r_coronas_intensity.value > 0.0f && !r_envmap;
}

qboolean R_Coronas_WantDepth (void)
{
	return R_Coronas_Active () && r_coronas_occlusion.integer != 0;
}

/* Does the world hull block the line from the eye to `org`, short of the
 * flare's own sphere?  Stops `bias` short, as the depth test lets that much
 * in front of the light pass.  The trace is set up as CL_Tracepos_f sets
 * it: a miss writes nothing. */
static qboolean Corona_Traced (const vec3_t org, float dist, float bias)
{
	hull_t	*hull = &cl.worldmodel->hulls[0];
	trace_t	trace;
	vec3_t	end, d;

	if (dist <= bias)
		return false;
	VectorSubtract (org, r_origin, d);
	VectorMA (r_origin, (dist - bias) / dist, d, end);
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	SV_RecursiveHullCheck (hull, hull->firstclipnode, 0, 1, r_origin, end, &trace);
	return trace.fraction < 1;
}

/* One light's flare onto the batch, or the reason it is left out.  `color`
 * is the light's colour with its corona, style and the cvars folded in. */
static qboolean Corona_Add (const vec3_t org, const float color[3], float radius,
			    qboolean trace, const rtlight_t *maplight)
{
	static const float	corner[4][2] = { {-1, -1}, {-1, 1}, {1, 1}, {1, -1} };
	vec3_t	d;
	double	dist;
	float	f, tap;
	int	i;

	if (!(radius > 0.0f))
	{
		cor_stat.empty++;
		return false;
	}
	for (i = 0; i < 4; i++)
	{
		if (DotProduct (org, frustum[i].normal) - frustum[i].dist <= -radius)
		{
			cor_stat.frustum++;
			return false;
		}
	}
	dist = RTL_ViewDistance (org, r_origin);
	f = Corona_DistanceFade (dist, r_coronas_mindist.value, r_coronas_fadedist.value);
	if (!(f > 0.0f))
	{
		cor_stat.too_close++;
		return false;
	}
	if (maplight)
	{
		f *= RTL_DistanceFade (maplight, dist);
		if (f <= 0.0f)
		{
			cor_stat.faded++;
			return false;
		}
	}
	if (trace && Corona_Traced (org, dist, CORONA_BIAS))
	{
		cor_stat.traced++;
		return false;
	}
	VectorSubtract (org, r_origin, d);
	f *= Fog_GlowVisibility (dist, d);
	if (!(f > 0.0f))
	{
		cor_stat.fogged++;
		return false;
	}

	if (GL_ImmCount () > GL_IMM_MAX_VERTS - 4)
	{
		GL_ImmEnd (GL_QUADS, &gl_shader_corona);
		GL_ImmBegin ();
	}
	tap = Corona_TapRadius (radius);
	GL_ImmColor4f (color[0] * f, color[1] * f, color[2] * f, CORONA_BIAS);
	GL_ImmLMCoord2f (radius, tap);
	for (i = 0; i < 4; i++)
	{
		GL_ImmTexCoord2f (corner[i][0], corner[i][1]);
		GL_ImmVertex3f (org[0], org[1], org[2]);
	}
	return true;
}

static void Corona_MapLights (float scale, qboolean trace)
{
	const byte	*pvs = NULL;
	int		i, n = R_RTLights_Count ();

	if (!R_RTLights_Shading ())
		return;
	for (i = 0; i < n; i++)
	{
		const rtlight_t	*l = R_RTLights_Get (i);
		float		s, c[3];
		int		leaf;

		if (!(l->corona > 0.0f) || (l->flags & RTL_DARK))
			continue;
		s = d_lightstylevalue[l->style] * (1.0f / 256.0f);
		if (s <= 0.0f)
		{
			cor_stat.style++;
			continue;
		}
		/* Maps without an enabled flare need no visibility row. */
		if (!pvs && !r_novis.integer && r_viewleaf)
			pvs = Mod_LeafPVS (r_viewleaf, cl.worldmodel);
		if (pvs)
		{
			leaf = l->leaf;
			if (leaf < 0 || leaf >= cl.worldmodel->numleafs || !(pvs[leaf >> 3] & (1 << (leaf & 7))))
			{
				cor_stat.pvs++;
				continue;
			}
		}
		if (!Corona_Color (l->color, s * l->corona * scale, c))
		{
			cor_stat.empty++;
			continue;
		}
		if (Corona_Add (l->origin, c, l->radius * l->coronasize, trace, l))
			cor_mapflares[cor_stat.maplights++] = l;
	}
}

static void Corona_DynamicLights (float scale, qboolean trace)
{
	int		i, j;
	dlight_t	*dl = cl_dlights;

	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		float	c[3], s = CORONA_DLIGHT * scale;
		vec3_t	d;

		if (dl->die < cl.time || !(dl->radius > 0.0f) || dl->dark)
			continue;
		/* the player's own light (muzzle flash, a carried torch) lights
		 * the view, it is not seen from it -- FTEQW skips it too */
		if (dl->key == cl.viewentity && !chase_active.integer)
			continue;
		if (!Corona_Color (dl->color, s, c))
		{
			cor_stat.empty++;
			continue;
		}
		/* Only torch lights duplicate map sources. A missile passing the
		 * same torch must keep its own flare. */
		if (cor_stat.maplights && dl->key > 0 && dl->key < cl.num_entities &&
		    (R_GetPimpFlags (&cl_entities[dl->key], NULL) & XF_TORCH_GLOW))
		{
			for (j = 0; j < cor_stat.maplights; j++)
			{
				VectorSubtract (dl->origin, cor_mapflares[j]->origin, d);
				if (DotProduct (d, d) < CORONA_SAME_LIGHT * CORONA_SAME_LIGHT)
					break;
			}
			if (j < cor_stat.maplights)
			{
				cor_stat.same++;
				continue;
			}
		}
		if (Corona_Add (dl->origin, c, dl->radius * CORONA_DLIGHT_SIZE, trace, NULL))
			cor_stat.dlights++;
	}
}

void R_DrawCoronas (void)
{
	float		scale, proj[16], window[16] = {0}, za, zb;
	GLuint		depth = 0;
	qboolean	trace, cull, depth_test, depth_mask;

	memset (&cor_stat, 0, sizeof(cor_stat));
	if (!R_Coronas_Active () || cls.state != ca_active || !cl.worldmodel)
		return;
	scale = r_coronas.value * r_coronas_intensity.value;

	if (R_Coronas_WantDepth ())
		depth = GL_CoronaDepth_GetTex ();
	if (depth)
	{
		GLint	vp[4];

		GL_GetProjection (proj);
		if (Corona_DepthParams (proj, gl_clipcontrol_able, gldepthmin, gldepthmax, &za, &zb))
		{
			/* (NDC xy, 1/view distance, 1) -> window xyz. The view
			 * can occupy only part of a scaled render target. */
			R_GetViewport (vp);
			window[0] = 0.5f * vp[2];
			window[5] = 0.5f * vp[3];
			window[10] = -zb;
			window[12] = vp[0] + window[0];
			window[13] = vp[1] + window[5];
			window[14] = za;
			window[15] = 1.0f;
		}
		else
			depth = 0;
	}
	trace = r_coronas_occlusion.integer && !depth;
	cor_stat.occlusion = depth ? "depth" : trace ? "traced" : "off";

	/* State first: a full batch flushes from inside Corona_Add.  A
	 * billboard has no back to cull. */
	cull = R_GetCull ();
	depth_test = R_GetDepthTest ();
	depth_mask = R_GetDepthMask ();
	R_SetCull (false);
	R_SetDepthTest (false);
	R_SetDepthMask (false);
	R_SetBlend (true);
	R_SetBlendFunc (GL_ONE, GL_ONE);
	R_BindTextureSlot (1, depth ? depth : gl_null_fb_texture);
	R_SetViewProj (window);

	GL_ImmBegin ();
	Corona_MapLights (scale, trace);
	Corona_DynamicLights (scale, trace);
	GL_ImmEnd (GL_QUADS, &gl_shader_corona);	/* nothing when nothing was added */

	/* The immediate attributes are sticky. */
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, 1.0f);
	GL_ImmLMCoord2f (0.0f, 0.0f);
	GL_ImmTexCoord2f (0.0f, 0.0f);
	R_SetBlend (false);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetDepthMask (depth_mask);
	R_SetDepthTest (depth_test);
	R_SetCull (cull);
}

static void R_Coronas_Info_f (void)
{
	/* Disconnect stops world rendering, so no new frame clears the counters. */
	if (cls.state != ca_active || !cl.worldmodel || !R_Coronas_Active ())
		memset (&cor_stat, 0, sizeof(cor_stat));
	Con_Printf ("r_coronas: %d map lights, %d dynamic lights submitted; occlusion %s; "
		    "left out %d style off, %d PVS, %d frustum, %d near, %d faded, "
		    "%d traced, %d fogged, %d no output, %d on a map light\n",
		    cor_stat.maplights, cor_stat.dlights,
		    cor_stat.occlusion ? cor_stat.occlusion : "inactive",
		    cor_stat.style, cor_stat.pvs, cor_stat.frustum, cor_stat.too_close,
		    cor_stat.faded, cor_stat.traced, cor_stat.fogged, cor_stat.empty, cor_stat.same);
}

void R_Coronas_Init (void)
{
	Cvar_RegisterVariable (&r_coronas);
	Cvar_RegisterVariable (&r_coronas_intensity);
	Cvar_RegisterVariable (&r_coronas_occlusion);
	Cvar_RegisterVariable (&r_coronas_mindist);
	Cvar_RegisterVariable (&r_coronas_fadedist);
	Cmd_AddCommand ("r_coronas_info", R_Coronas_Info_f);
}
