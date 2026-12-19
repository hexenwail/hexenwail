/* gl_rtlights.c -- the map's realtime lights: extraction and debug view
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * GitHub #158, slice 1 (docs/design/realtime-lighting.md).  On every new
 * map, r_rtlights_parse.c reads the entity lump into the lights the light
 * compiler baked; this file drops the ones whose origin is in solid (they lit
 * nothing in the bake either, since every ray from them starts blocked) and
 * keeps the rest for the realtime pass to come.
 *
 * Nothing here changes how a frame looks unless r_rtlights_show is set:
 *   1  a marker per light, its colour times its lightstyle's current value,
 *      so a flickering torch flickers and a switched-off light goes dim
 *   2  plus each light's reach (three great circles) and a spotlight's cone
 *   3  as 2, through walls
 * r_rtlights_list prints the set.
 *
 * Built for both GL tiers (desktop and GLES / WebGL2): extraction is CPU
 * work and the markers are GL_Imm lines.  WEBSOFT does not compile this
 * file, and nothing outside the GL renderer names anything in it.
 */

#include "quakedef.h"
#include "gl_pipeline.h"
#include "gl_shader.h"
#include "gl_vbo.h"
#include "r_rtlights.h"

cvar_t	r_rtlights_show = {"r_rtlights_show", "0", CVAR_NONE};

static rtlight_t	rtl_lights[RTL_MAX_LIGHTS];
static rtworld_t	rtl_world;
static int		rtl_numlights;
static int		rtl_insolid;	/* parsed, then dropped: origin in solid */
static const qmodel_t	*rtl_model;	/* the world the set was built for */

int R_RTLights_Count (void)
{
	return (rtl_model && rtl_model == cl.worldmodel) ? rtl_numlights : 0;
}

const rtlight_t *R_RTLights_Get (int i)
{
	if (i < 0 || i >= R_RTLights_Count ())
		return NULL;
	return &rtl_lights[i];
}

const rtworld_t *R_RTLights_World (void)
{
	return &rtl_world;
}

/* Is a light's origin in solid, as light.exe's TestLine sees it
 * (utils/light/trace.c)?  Not Mod_PointInLeaf: TestLine sends a point within
 * ON_EPSILON (0.1) behind a plane to the front, and wall torches sit exactly
 * on their wall's plane, so the engine's strict `d > 0` would drop lights the
 * bake used. */
#define RTL_ON_EPSILON	0.1f

static qboolean RTL_OriginSolid (const qmodel_t *model, const float p[3])
{
	const mnode_t	*node = model->nodes;

	while (node->contents >= 0)
	{
		const mplane_t	*plane = node->plane;
		float		d = DotProduct (p, plane->normal) - plane->dist;

		node = node->children[d > -RTL_ON_EPSILON ? 0 : 1];
	}
	return node->contents == CONTENTS_SOLID;
}

void R_RTLights_NewMap (void)
{
	int	i, kept;

	rtl_numlights = 0;
	rtl_insolid = 0;
	rtl_model = NULL;
	memset (&rtl_world, 0, sizeof(rtl_world));
	if (!cl.worldmodel || !cl.worldmodel->entities)
		return;

	RTL_ParseEntities (cl.worldmodel->entities, cl.worldmodel->haslit,
			   rtl_lights, RTL_MAX_LIGHTS, &rtl_world);

	for (i = kept = 0; i < rtl_world.numlights; i++)
	{
		if (RTL_OriginSolid (cl.worldmodel, rtl_lights[i].origin))
		{
			rtl_insolid++;
			continue;
		}
		if (kept != i)
			rtl_lights[kept] = rtl_lights[i];
		kept++;
	}
	rtl_numlights = rtl_world.numlights = kept;
	rtl_model = cl.worldmodel;

	if (rtl_world.overflow)
		Con_Printf ("rtlights: %d lights past the %d kept, ignored\n",
			    rtl_world.overflow, RTL_MAX_LIGHTS);
	Con_DPrintf ("rtlights: %d lights (%d in solid dropped) from %d entities\n",
		     rtl_numlights, rtl_insolid, rtl_world.numentities);
}

static void R_RTLights_List_f (void)
{
	int	i;

	if (!R_RTLights_Count () && !rtl_model)
	{
		Con_Printf ("rtlights: no map\n");
		return;
	}
	for (i = 0; i < rtl_numlights; i++)
	{
		const rtlight_t	*l = &rtl_lights[i];

		Con_Printf ("%4d ent %4d %-26s (%5.0f %5.0f %5.0f) light %4.0f style %3d "
			    "color %.2f %.2f %.2f",
			    i, l->entnum, l->classname,
			    l->origin[0], l->origin[1], l->origin[2],
			    l->light, l->style, l->color[0], l->color[1], l->color[2]);
		if (l->flags & RTL_SPOT)
			Con_Printf (" spot %.0f deg (%.2f %.2f %.2f)",
				    acos (l->spotcos) * (360.0 / M_PI),
				    l->spotdir[0], l->spotdir[1], l->spotdir[2]);
		if (l->formula != RTL_FORMULA_LINEAR || l->atten != 1.0f)
			Con_Printf (" delay %d wait %g", l->formula, l->atten);
		if (l->flags & RTL_DARK)
			Con_Printf (" dark");
		Con_Printf (" reach %.0f\n", l->radius);
	}
	Con_Printf ("rtlights: %d lights, %d in solid dropped, %d past the cap, "
		    "%d entities\n", rtl_numlights, rtl_insolid, rtl_world.overflow,
		    rtl_world.numentities);
	Con_Printf ("world: %s rules, minlight %g, sunlight %g dir (%.2f %.2f %.2f) "
		    "from %d sun lights%s\n",
		    (rtl_world.flags & RTW_MODERN) ? "tyrlite / ericw-tools" : "light.exe",
		    rtl_world.minlight, rtl_world.sunlight,
		    rtl_world.sun_dir[0], rtl_world.sun_dir[1], rtl_world.sun_dir[2],
		    rtl_world.numsuns,
		    (rtl_world.flags & RTW_EXTRAS) ?
		    ", plus baked lighting no entity describes (surface lights, bounce or a sun dome)" : "");
}

/* ------------------------------------------------------------------ */
/* r_rtlights_show                                                     */
/* ------------------------------------------------------------------ */

#define RTL_CIRCLE_SEGS		24
#define RTL_MARKER		8.0f
/* Worst case one light adds: a cross, a spot line, three circles, four
 * cone edges.  Flushing below this keeps a batch under GL_IMM_MAX_VERTS. */
#define RTL_LIGHT_VERTS		(6 + 2 + 3 * RTL_CIRCLE_SEGS * 2 + 4 * 2)

static void RTL_Line (const float a[3], const float b[3])
{
	GL_ImmVertex3f (a[0], a[1], a[2]);
	GL_ImmVertex3f (b[0], b[1], b[2]);
}

/* A circle of radius r around o in the plane spanned by unit u and v. */
static void RTL_Circle (const float o[3], const float u[3], const float v[3], float r)
{
	int	i, k;
	float	p0[3], p1[3];

	for (i = 0; i < RTL_CIRCLE_SEGS; i++)
	{
		float	a0 = (float)i * (2.0f * (float)M_PI / RTL_CIRCLE_SEGS);
		float	a1 = (float)(i + 1) * (2.0f * (float)M_PI / RTL_CIRCLE_SEGS);

		for (k = 0; k < 3; k++)
		{
			p0[k] = o[k] + r * (cosf (a0) * u[k] + sinf (a0) * v[k]);
			p1[k] = o[k] + r * (cosf (a1) * u[k] + sinf (a1) * v[k]);
		}
		RTL_Line (p0, p1);
	}
}

/* Two unit vectors perpendicular to unit d and to each other. */
static void RTL_Basis (const float d[3], float u[3], float v[3])
{
	float	axis[3] = {0, 0, 0}, len;

	axis[(fabsf (d[2]) < 0.9f) ? 2 : 0] = 1.0f;
	CrossProduct (d, axis, u);
	len = sqrtf (DotProduct (u, u));
	VectorScale (u, 1.0f / len, u);
	CrossProduct (d, u, v);
}

static void RTL_DrawLight (const rtlight_t *l, int mode)
{
	static const float	ax[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
	float	a[3], b[3], s, r, g, bl;
	int	k;

	/* The lightstyle's value as the lightmap path reads it (8.8 fixed,
	 * 256 = full), so the marker follows the light's flicker and switch. */
	s = d_lightstylevalue[l->style] * (1.0f / 256.0f);
	if (s > 1.0f) s = 1.0f;
	s = 0.2f + 0.8f * s;
	if (l->flags & RTL_DARK)
	{
		r = 0.6f; g = 0.0f; bl = 0.8f;
	}
	else
	{
		r = l->color[0]; g = l->color[1]; bl = l->color[2];
	}
	GL_ImmColor4f (r * s, g * s, bl * s, 1.0f);

	for (k = 0; k < 3; k++)
	{
		int c;
		for (c = 0; c < 3; c++)
		{
			a[c] = l->origin[c] - ax[k][c] * RTL_MARKER;
			b[c] = l->origin[c] + ax[k][c] * RTL_MARKER;
		}
		RTL_Line (a, b);
	}
	if (l->flags & RTL_SPOT)
	{
		for (k = 0; k < 3; k++)
			b[k] = l->origin[k] + l->spotdir[k] * RTL_MARKER * 4.0f;
		RTL_Line (l->origin, b);
	}
	if (mode < 2)
		return;

	GL_ImmColor4f (r * s, g * s, bl * s, 0.35f);
	if (l->flags & RTL_SPOT)
	{
		/* Four edges of the cone, out to where the light runs out. */
		float	u[3], v[3], sn = sqrtf (q_max (0.0f, 1.0f - l->spotcos * l->spotcos));
		int	e;

		RTL_Basis (l->spotdir, u, v);
		for (e = 0; e < 4; e++)
		{
			float	cu = (e == 0) ? 1.0f : (e == 1) ? -1.0f : 0.0f;
			float	cv = (e == 2) ? 1.0f : (e == 3) ? -1.0f : 0.0f;

			for (k = 0; k < 3; k++)
				b[k] = l->origin[k] + l->radius *
				       (l->spotdir[k] * l->spotcos + (u[k] * cu + v[k] * cv) * sn);
			RTL_Line (l->origin, b);
		}
	}
	else
	{
		RTL_Circle (l->origin, ax[0], ax[1], l->radius);
		RTL_Circle (l->origin, ax[0], ax[2], l->radius);
		RTL_Circle (l->origin, ax[1], ax[2], l->radius);
	}
}

void R_RTLights_DrawDebug (void)
{
	int	i, mode = r_rtlights_show.integer;

	if (mode <= 0 || !R_RTLights_Count () || cls.state != ca_active)
		return;

	R_SetDepthTest (mode < 3);
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	GL_ImmBegin ();
	for (i = 0; i < rtl_numlights; i++)
	{
		if (GL_ImmCount () > GL_IMM_MAX_VERTS - RTL_LIGHT_VERTS)
		{
			GL_ImmEnd (GL_LINES, &gl_shader_flat);
			GL_ImmBegin ();
		}
		RTL_DrawLight (&rtl_lights[i], mode);
	}
	GL_ImmEnd (GL_LINES, &gl_shader_flat);

	R_SetBlend (false);
	R_SetDepthTest (true);
}

void R_RTLights_Init (void)
{
	Cvar_RegisterVariable (&r_rtlights_show);
	Cmd_AddCommand ("r_rtlights_list", R_RTLights_List_f);
}
