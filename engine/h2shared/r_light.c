/*
 * r_light.c
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "r_local.h"
#include "r_dlightvis.h"
#include "r_dlightmark.h"
#include "bspx_lightgrid.h"

cvar_t	r_lightgrid = {"r_lightgrid", "1", CVAR_ARCHIVE};

int	r_dlightframecount;

/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

/*
=============
R_MarkLights
=============
*/
void R_MarkLights (dlight_t *light, int lnum, mnode_t *node, const entity_t *ent)
{
	mplane_t	*splitplane;
	float		dist;
	msurface_t	*surf;
	int			i;

	if (node->contents < 0)
		return;

	splitplane = node->plane;
	dist = DotProduct (light->origin, splitplane->normal) - splitplane->dist;

	if (light->radius > 0)
	{
		if (dist > light->radius)
		{
			R_MarkLights (light, lnum, node->children[0], ent);
			return;
		}
		if (dist < -light->radius)
		{
			R_MarkLights (light, lnum, node->children[1], ent);
			return;
		}
	}
	else
	{
		if (dist > -light->radius)
		{
			R_MarkLights (light, lnum, node->children[0], ent);
			return;
		}
		if (dist < light->radius)
		{
			R_MarkLights (light, lnum, node->children[1], ent);
			return;
		}
	}

// mark the polygons
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		/* Not a face the light is behind (GitHub #97); see gl_rlight.c's twin. */
		if (r_dlight_occlusion.integer >= 1 && !(surf->flags & SURF_DRAWTURB) &&
		    ((surf->flags & SURF_PLANEBACK) ? -dist : dist) < -DLIGHT_PLANE_EPSILON)
			continue;
		/* ...nor one it cannot see (#97 P2); see gl_rlight.c's twin. */
		if (!ent && r_dlight_occlusion.integer >= 1 &&
		    !R_DlightVis_Surface (lnum, surf))
			continue;
		if (surf->dlightframe != r_dlightframecount)
		{
			DLIGHTBITS_CLEAR (surf->dlightbits);
			surf->dlightframe = r_dlightframecount;
			surf->dlightent = ent;
			surf->dlightmarks = NULL;
		}
		/* a second entity sharing this submodel: see gl_rlight.c's twin (#496) */
		else if (ent != surf->dlightent || surf->dlightmarks)
			R_DlightMark_Shared (surf, lnum, ent, r_dlightframecount);
		DLIGHTBIT_SET (surf->dlightbits, lnum);
	}

	R_MarkLights (light, lnum, node->children[0], ent);
	R_MarkLights (light, lnum, node->children[1], ent);
}


/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int		i;
	dlight_t	*l;

	R_DlightVis_BeginFrame ();

	if (!r_dynamic.integer)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
						//  advanced yet for this frame
	l = cl_dlights;

	for (i = 0; i < MAX_DLIGHTS; i++, l++)
	{
		if (l->die < cl.time || !l->radius)
			continue;
		R_MarkLights (l, i, cl.worldmodel->nodes, NULL);
	}
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

static int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end)
{
	int			r;
	float		front, back, frac;
	int			side;
	mplane_t	*plane;
	vec3_t		mid;
	msurface_t	*surf;
	int			s, t, ds, dt;
	int			i;
	mtexinfo_t	*tex;
	byte		*lightmap;
	unsigned int	scale;
	int			maps;

loc0: // surgeon: optimized recursion

	if (node->contents < 0)
		return -1;		// didn't hit anything

// calculate mid point

// optimization borrowed from LordHavoc (darkplaces engine)
	plane = node->plane;
	if (plane->type < 3)
	{
		front = start[plane->type] - plane->dist;
		back = end[plane->type] - plane->dist;
	}
	else
	{
		front = DotProduct (start, plane->normal) - plane->dist;
		back = DotProduct (end, plane->normal) - plane->dist;
	}
	side = front < 0;

	/*if ( (back < 0) == side)
		return RecursiveLightPoint (node->children[side], start, end);*/

// optimization borrowed from LordHavoc (darkplaces engine)
	if ((back < 0) == side)
	{
		node = node->children[side];
		goto loc0;
	}

	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;

// go down front side
	r = RecursiveLightPoint (node->children[side], start, mid);
	if (r >= 0)
		return r;		// hit something

	if ( (back < 0) == side )
		return -1;		// didn't hit anuthing

// check for impact on this node

	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		if (surf->flags & SURF_DRAWTILED)
			continue;	// no lightmaps

		tex = surf->texinfo;

		/* added double casts so that 64 bit/sse2 builds' precision
		 * matches that of x87 floating point. took from QuakeSpasm,
		 * patch by Eric Wasylishen.  */
		s = DotProductDBL(mid, tex->vecs[0]) + (double)tex->vecs[0][3];
		t = DotProductDBL(mid, tex->vecs[1]) + (double)tex->vecs[1][3];

		if (s < surf->texturemins[0] || t < surf->texturemins[1])
			continue;

		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];

		if (ds > surf->extents[0] || dt > surf->extents[1])
			continue;

		if (!surf->samples)
			return 0;

		ds >>= 4;
		dt >>= 4;

		lightmap = surf->samples;
		r = 0;
		if (lightmap)
		{
			lightmap += dt * ((surf->extents[0] >> 4) + 1) + ds;

			for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
			{
				scale = d_lightstylevalue[surf->styles[maps]];
				r += *lightmap * scale;
				lightmap += ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
			}

			r >>= 8;
		}

		return r;
	}

// go down back side
	//return RecursiveLightPoint (node->children[!side], mid, end);

// surgeon: optimized recursion
	node = node->children[!side];
	VectorCopy(start, mid);
	goto loc0;
}

int R_LightPoint (vec3_t p)
{
	vec3_t		end;
	vec3_t		lgcolor;
	int			r;

	if (!cl.worldmodel->lightdata)
		return 255;

	if (cl.worldmodel->lightgrid && r_lightgrid.integer &&
	    BSPX_LightGridSample (cl.worldmodel->lightgrid, p, d_lightstylevalue, 256, lgcolor))
	{
		r = (int)((lgcolor[0] + lgcolor[1] + lgcolor[2]) / 3.0f + 0.5f);
		if (r < 0)
			r = 0;
		if (r < r_refdef.ambientlight)
			r = r_refdef.ambientlight;
		return r;
	}

	end[0] = p[0];
	end[1] = p[1];
	end[2] = p[2] - 2048;

	r = RecursiveLightPoint (cl.worldmodel->nodes, p, end);

	if (r == -1)
		r = 0;

	if (r < r_refdef.ambientlight)
		r = r_refdef.ambientlight;

	return r;
}

