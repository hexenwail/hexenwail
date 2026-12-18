/*
 * r_light.c
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_lightcluster.h"
#include "r_dlightvis.h"
#include "r_dlightmark.h"
#include "gl_lightprobe.h"

static int	r_dlightframecount;

cvar_t	r_lerplightstyles = {"r_lerplightstyles", "1", CVAR_ARCHIVE};	/* smooth lightstyle interpolation */


/*
==================
R_AnimateLight
==================
*/
void R_AnimateLight (void)
{
	int	i, c, v, v_next, len;
	float	time_scaled, frac;
	int	light_curr, light_next;
	float	rates[3];
	int	locus[3];
	float	fracs[3];

	/* Compute integer frame index and fractional part for each rate */
	rates[0] = cl.time * 10;	/* 10 Hz */
	rates[1] = cl.time * 20;	/* 20 Hz */
	rates[2] = cl.time * 30;	/* 30 Hz */
	for (i = 0; i < 3; i++)
	{
		locus[i] = (int)rates[i];
		fracs[i] = rates[i] - locus[i];
	}

	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		if (!cl_lightstyle[i].length)
		{ /* No style def */
			d_lightstylevalue[i] = 256;
			continue;
		}
		/* r_flatlightstyles: hold the style at a constant level instead of
		 * animating it -- 1 = its mean frame, 2 = its brightest.  Both come
		 * off the precomputed fields (CL_SetLightstyleLevels), which is also
		 * where the '1'/'2'/'3' rate-prefix character is stripped, so this
		 * needs no knowledge of the two map layouts below.  uhexen2-a5nn.11. */
		if (r_flatlightstyles.integer == 1 || r_flatlightstyles.integer == 2)
		{
			c = (r_flatlightstyles.integer == 2) ? cl_lightstyle[i].peak
							     : cl_lightstyle[i].average;
			d_lightstylevalue[i] = (c - 'a') * 22;
			continue;
		}
		c = cl_lightstyle[i].map[0];
		if (c == '1' || c == '2' || c == '3')
		{ /* Explicit anim rate */
			int rate_idx = c - '1';
			if (cl_lightstyle[i].length == 1)
			{ /* Bad style def */
				d_lightstylevalue[i] = 256;
				continue;
			}
			len = cl_lightstyle[i].length - 1;
			v = locus[rate_idx] % len;
			v_next = (v + 1) % len;
			frac = fracs[rate_idx];
			light_curr = (cl_lightstyle[i].map[v + 1] - 'a') * 22;
			light_next = (cl_lightstyle[i].map[v_next + 1] - 'a') * 22;
		}
		else
		{ /* Default anim rate (10 Hz) */
			len = cl_lightstyle[i].length;
			v = locus[0] % len;
			v_next = (v + 1) % len;
			frac = fracs[0];
			light_curr = (cl_lightstyle[i].map[v] - 'a') * 22;
			light_next = (cl_lightstyle[i].map[v_next] - 'a') * 22;
		}
		/* Smoothly interpolate between current and next light level */
		if (r_lerplightstyles.integer)
			d_lightstylevalue[i] = (int)(light_curr + (light_next - light_curr) * frac);
		else
			d_lightstylevalue[i] = light_curr;
	}
}

/*
=============================================================================

DYNAMIC LIGHTS BLEND RENDERING

=============================================================================
*/

static void AddLightBlend (float r, float g, float b, float a2)
{
	float	a;

	v_blend[3] = a = v_blend[3] + a2*(1-v_blend[3]);

	a2 = a2/a;

	v_blend[0] = v_blend[0]*(1-a2) + r*a2;
	v_blend[1] = v_blend[1]*(1-a2) + g*a2;
	v_blend[2] = v_blend[2]*(1-a2) + b*a2;
}


#define DLIGHT_BUBBLE_WEDGES		16
static float	bubble_sintable[DLIGHT_BUBBLE_WEDGES+1];
static float	bubble_costable[DLIGHT_BUBBLE_WEDGES+1];

void R_InitBubble (void)
{
	float	a;
	int			i;
	float	*bub_sin, *bub_cos;

	bub_sin = bubble_sintable;
	bub_cos = bubble_costable;

	for (i = DLIGHT_BUBBLE_WEDGES; i >= 0; i--)
	{
		a = i / ((float)DLIGHT_BUBBLE_WEDGES) * M_PI * 2;
		*bub_sin++ = sin(a);
		*bub_cos++ = cos(a);
	}
}


static void R_RenderDlight (dlight_t *light)
{
	int		i, j;
	vec3_t	v;
	float	rad;
	float	*bub_sin, *bub_cos;

	bub_sin = bubble_sintable;
	bub_cos = bubble_costable;
	rad = light->radius * 0.35;

	VectorSubtract (light->origin, r_origin, v);
	if (VectorLengthFast (v) < rad)
	{	// view is inside the dlight
		AddLightBlend (1, 0.5, 0, light->radius * 0.0003);
		return;
	}

	GL_ImmBegin();

	if (light->color[0] || light->color[1] || light->color[2])
	{
		GL_ImmColor4f(light->color[0], light->color[1], light->color[2], light->color[3]);
	}
	else
	{
#ifndef H2W
		GL_ImmColor3f(0.2, 0.1, 0.0);
#else
		GL_ImmColor3f(0.2, 0.1, 0.05);
#endif
	}

	for (i = 0; i < 3; i++)
		v[i] = light->origin[i] - vpn[i]*rad;

	GL_ImmVertex3f(v[0], v[1], v[2]);
	GL_ImmColor3f(0, 0, 0);

	for (i = DLIGHT_BUBBLE_WEDGES; i >= 0; i--)
	{
		for (j = 0; j < 3; j++)
			v[j] = light->origin[j] + (vright[j] * (*bub_cos) + vup[j] * (*bub_sin)) * rad;

		bub_sin++;
		bub_cos++;

		GL_ImmVertex3f(v[0], v[1], v[2]);
	}
	GL_ImmEnd(GL_TRIANGLE_FAN, &gl_shader_flat);
}

/*
=============
R_RenderDlights
=============
*/
void R_RenderDlights (void)
{
	int		i;
	dlight_t	*l;

	if (!gl_flashblend.integer)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
						//  advanced yet for this frame
	R_SetDepthMask (false);
	R_SetBlend (true);
	GL_SetAlphaThreshold(0.0f);
	R_SetBlendFunc (GL_ONE, GL_ONE);

	l = cl_dlights;
	for (i = 0; i < MAX_DLIGHTS; i++, l++)
	{
		if (l->die < cl.time || !l->radius)
			continue;
		R_RenderDlight (l);
	}

	GL_SetAlphaThreshold(0.01f);
	R_SetBlend (false);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetDepthMask (true);
}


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
#if 0	/* the original version from ID */
/* msurface_t::dlightbits is spelled with a literal 4 in render.h, model.h
 * and gl_model.h, which cannot see MAX_DLIGHTS.  This is what keeps them
 * honest: raising the pool past 128 without adding words there would
 * overflow the array silently.  uhexen2-liqz */
COMPILE_TIME_ASSERT(dlightbits, DLIGHTBITS_WORDS <= 4);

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

// mark the polygons
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		if (surf->dlightframe != r_dlightframecount)
		{
			DLIGHTBITS_CLEAR (surf->dlightbits);
			surf->dlightframe = r_dlightframecount;
			surf->dlightent = ent;
			surf->dlightmarks = NULL;
		}
		else if (ent != surf->dlightent || surf->dlightmarks)
			R_DlightMark_Shared (surf, lnum, ent, r_dlightframecount);
		DLIGHTBIT_SET (surf->dlightbits, lnum);
	}

	R_MarkLights (light, lnum, node->children[0], ent);
	R_MarkLights (light, lnum, node->children[1], ent);
}
#else	/* the major speedup version by Lord Havoc */
void R_MarkLights (dlight_t *light, int lnum, mnode_t *node, const entity_t *ent)
{
	mplane_t	*splitplane;
	float		l, dist, maxdist;
	msurface_t	*surf;
	int		i, j, s, t;
	vec3_t		impact;

loc0:
	if (node->contents < 0)
		return;

	splitplane = node->plane;
	if (splitplane->type < 3)
		dist = light->origin[splitplane->type] - splitplane->dist;
	else
		dist = DotProduct (light->origin, splitplane->normal) - splitplane->dist;

	if (dist > light->radius)
	{
		node = node->children[0];
		goto loc0;
	}
	if (dist < -light->radius)
	{
		node = node->children[1];
		goto loc0;
	}

	maxdist = light->radius * light->radius;

// mark the polygons
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{	// eliminates marking of surfaces too far away from light,
		// thus preventing unnecessary renders and uploads
		/* ...and behind it (GitHub #97).  dist is to the node's plane,
		 * which is every one of its surfaces' plane; a SURF_PLANEBACK
		 * surface faces the other way.  The descent below is unchanged:
		 * only whether THIS surface takes the light is. */
		if (r_dlight_occlusion.integer >= 1 && !(surf->flags & SURF_DRAWTURB) &&
		    ((surf->flags & SURF_PLANEBACK) ? -dist : dist) < -DLIGHT_PLANE_EPSILON)
			continue;
		for (j = 0; j < 3; j++)
			impact[j] = light->origin[j] - surf->plane->normal[j]*dist;

		// clamp center of light to corner and check brightness
		l = DotProduct (impact, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3] - surf->texturemins[0];
		s = l + 0.5;
		if (s < 0)
			s = 0;
		else if (s > surf->extents[0])
			s = surf->extents[0];
		s = l - s;
		l = DotProduct (impact, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3] - surf->texturemins[1];
		t = l + 0.5;
		if (t < 0)
			t = 0;
		else if (t > surf->extents[1])
			t = surf->extents[1];
		t = l - t;

		// compare to minimum light
		if ((s*s + t*t + dist*dist) < maxdist)
		{
			/* ...and that it can see (GitHub #97 P2, r_dlightvis.c).
			 * World surfaces only: see there for why. */
			if (!ent && r_dlight_occlusion.integer >= 1 &&
			    !R_DlightVis_Surface (lnum, surf))
				continue;
			if (surf->dlightframe != r_dlightframecount)
			{	// not dynamic until now
				DLIGHTBITS_CLEAR (surf->dlightbits);
				surf->dlightframe = r_dlightframecount;
				surf->dlightent = ent;
				surf->dlightmarks = NULL;
			}
			/* Already dynamic, and through another entity: one sharing
			 * this submodel.  Recorded per light, before the bit, so
			 * each light is measured in the space it came in through
			 * (GitHub #496, r_dlightmark.c). */
			else if (ent != surf->dlightent || surf->dlightmarks)
				R_DlightMark_Shared (surf, lnum, ent, r_dlightframecount);
			DLIGHTBIT_SET (surf->dlightbits, lnum);
		}
	}

	if (node->children[0]->contents >= 0)
		R_MarkLights (light, lnum, node->children[0], ent);
	if (node->children[1]->contents >= 0)
		R_MarkLights (light, lnum, node->children[1], ent);
}
#endif	/* end of 2 R_MarkLights versions */


/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int		i;
	dlight_t	*l;
	vec3_t		eye, pn, right, up;
	mplane_t	cull[4];

	/* Before either return: the CPU alias loops ask r_dlightvis.c too. */
	R_DlightVis_BeginFrame ();

	if (gl_flashblend.integer)
		return;

	/* The world fragment shaders are taking dynamic light from the froxel
	 * grid this frame, so none of the below must happen: marking a surface
	 * sets surf->dlightframe, which makes R_BuildLightMap rewrite its
	 * lightmap block and R_UploadLightmaps push the page to the GPU again.
	 * Doing that as well as shading from the grid would light every surface
	 * twice AND pay the per-frame upload the port exists to remove.
	 *
	 * This is the whole of the CPU-side gate.  It is enough because
	 * dlightframe is the only way a dlight reaches a world lightmap:
	 * R_AddDynamicLights is called from exactly one place and only when
	 * surf->dlightframe == r_framecount.  The two brush-entity marking loops
	 * (R_DrawBrushModel in gl_rsurf.c and its MDI twin in gl_rmain.c) carry
	 * the same check for the same reason.
	 *
	 * Alias models are NOT affected -- their dlight term is a separate CPU
	 * accumulation in R_SetupAliasLighting that never touches a lightmap.
	 * uhexen2-26bm. */
	if (R_LightCluster_ShadesWorld ())
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
						//  advanced yet for this frame

	/* Cull against THIS frame's camera, not the last one's.
	 *
	 * V_RenderView calls us before R_RenderView, and r_origin / frustum[]
	 * are written inside R_RenderScene by R_SetupFrame and R_SetFrustum --
	 * that is, after we run.  Culling against those globals judges every
	 * light by the previous frame's eye and view planes, so a light at a
	 * boundary winks out for a frame whenever the view turns, which is the
	 * "changes view angle" half of the field report.  r_refdef is already
	 * current here: SCR_CalcRefdef and V_CalcRefdef both ran before
	 * V_RenderView, so build the camera from it.  Into locals, because
	 * R_SetFrustum owns frustum[] and fills it for real a moment later.
	 * uhexen2-137k */
	VectorCopy (r_refdef.vieworg, eye);
	AngleVectors (r_refdef.viewangles, pn, right, up);
	R_BuildFrustum (eye, pn, right, up, r_refdef.fov_x, r_refdef.fov_y, cull);

	l = cl_dlights;

	for (i = 0; i < MAX_DLIGHTS; i++, l++)
	{
		float reach;
		int side;
		qboolean culled;
		if (l->die < cl.time || !l->radius)
			continue;

		/* Frustum cull: skip lights whose illumination sphere (radius =
		 * max range) is fully outside any view plane.  Nothing such a
		 * light touches can be on screen -- R_AddDynamicLights only
		 * reaches luxels within radius of it -- so this skips the BSP
		 * walk and the lightmap dirtying at no visible cost.  That is
		 * the whole of what uhexen2-si07 was after.
		 *
		 * There is deliberately NO distance cull any more.  It used to
		 * drop any light further than radius + 1024 from the eye, which
		 * is not a correctness test at all: a torch far down a hall
		 * lights the wall beside it and the player can see that wall.
		 * With a torch radius of 150 the cutoff landed at 1174 units --
		 * room scale -- so vanilla's torch lighting snapped on and off
		 * across ordinary play distances.  Removing it costs almost
		 * nothing, because R_MarkLights only descends into nodes within
		 * the light's own radius: a distant light is a short walk, not
		 * an expensive one.  uhexen2-137k
		 *
		 * fabs() on the radius because EF_SPIT allocates dark lights
		 * with a negative one (cl_main.c), for which (d < -l->radius)
		 * reads as (d < +120) and culls exactly the lights that are
		 * inside the frustum. */
		reach = fabs(l->radius);
		culled = false;
		for (side = 0; side < 4; side++)
		{
			float d = DotProduct(l->origin, cull[side].normal)
				- cull[side].dist;
			if (d < -reach)
			{
				culled = true;
				break;
			}
		}
		if (culled)
			continue;
		R_MarkLights (l, i, cl.worldmodel->nodes, NULL);
	}
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

vec3_t			lightspot;

/* R_LightPoint and its RecursiveLightPoint walk were removed: no GL caller
 * since the GL_LUMINANCE path went (7d6e6a5c1).  Models light through
 * R_LightPointColor below; the software renderer has its own R_LightPoint
 * in r_light.c.  GitHub #174 (h). */


/*
=============
InterpolateLightmap

Bilinear lightmap sample at (ds,dt) on surf, accumulated into color.
Split out of RecursiveLightPointColor so the light cache can replay it
every frame from a stored (surface, ds, dt) without re-walking the BSP --
that is what keeps animated lightstyles live on a cache hit.
Ironwail e2f39505.
=============
*/
static void InterpolateLightmap (vec3_t color, msurface_t *surf, int ds, int dt)
{
	byte	*lightmap;
	float	scale;
	int	maps, line3, step,
		dsfrac = ds & 15,
		dtfrac = dt & 15,
		r00 = 0, g00 = 0, b00 = 0,
		r01 = 0, g01 = 0, b01 = 0,
		r10 = 0, g10 = 0, b10 = 0,
		r11 = 0, g11 = 0, b11 = 0;

	/* A hit on the final luxel has zero fractional weight beyond it.
	 * Repeat that tap rather than reading past the row or style. */
	int width = (surf->extents[0] >> 4) + 1;
	step = dsfrac ? 3 : 0;
	line3 = dtfrac ? width * 3 : 0;
	lightmap = surf->samples + ((dt >> 4) * width + (ds >> 4)) * 3;
	for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
	{
		scale = (float) d_lightstylevalue[surf->styles[maps]] * 1.0 / 256.0;
		r00 += (float) lightmap[0] * scale;
		g00 += (float) lightmap[1] * scale;
		b00 += (float) lightmap[2] * scale;
		r01 += (float) lightmap[step+0] * scale;
		g01 += (float) lightmap[step+1] * scale;
		b01 += (float) lightmap[step+2] * scale;
		r10 += (float) lightmap[line3+0] * scale;
		g10 += (float) lightmap[line3+1] * scale;
		b10 += (float) lightmap[line3+2] * scale;
		r11 += (float) lightmap[line3+step+0] * scale;
		g11 += (float) lightmap[line3+step+1] * scale;
		b11 += (float) lightmap[line3+step+2] * scale;
		lightmap += width * ((surf->extents[1] >> 4) + 1) * 3;
	}

	color[0] += (float) ((int) ((((((((r11-r10) * dsfrac) >> 4) + r10)-((((r01-r00) * dsfrac) >> 4) + r00)) * dtfrac) >> 4) + ((((r01-r00) * dsfrac) >> 4) + r00)));
	color[1] += (float) ((int) ((((((((g11-g10) * dsfrac) >> 4) + g10)-((((g01-g00) * dsfrac) >> 4) + g00)) * dtfrac) >> 4) + ((((g01-g00) * dsfrac) >> 4) + g00)));
	color[2] += (float) ((int) ((((((((b11-b10) * dsfrac) >> 4) + b10)-((((b01-b00) * dsfrac) >> 4) + b00)) * dtfrac) >> 4) + ((((b01-b00) * dsfrac) >> 4) + b00)));
}

static int RecursiveLightPointColor (lightcache_t *cache, mnode_t *node, vec3_t start, vec3_t end)
{
	float		front, back, frac;
	vec3_t		mid;

loc0:
	if (node->contents < 0)
		return false;		// didn't hit anything

// calculate mid point
	if (node->plane->type < 3)
	{
		front = start[node->plane->type] - node->plane->dist;
		back = end[node->plane->type] - node->plane->dist;
	}
	else
	{
		front = DotProduct(start, node->plane->normal) - node->plane->dist;
		back = DotProduct(end, node->plane->normal) - node->plane->dist;
	}
	// LordHavoc: optimized recursion
	if ((back < 0) == (front < 0))
	{
		node = node->children[front < 0];
		goto loc0;
	}

	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;

// go down front side
	if (RecursiveLightPointColor (cache, node->children[front < 0], start, mid))
		return true;	// hit something
	else
	{
		int		i, ds, dt;
		msurface_t	*surf;
// check for impact on this node
		VectorCopy (mid, lightspot);
		surf = cl.worldmodel->surfaces + node->firstsurface;
		for (i = 0; i < node->numsurfaces; i++, surf++)
		{
			if (surf->flags & SURF_DRAWTILED)
				continue;	// no lightmaps
			ds = (int) ((float) DotProduct(mid, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3]);
			dt = (int) ((float) DotProduct(mid, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3]);
			if (ds < surf->texturemins[0] || dt < surf->texturemins[1])
				continue;

			ds -= surf->texturemins[0];
			dt -= surf->texturemins[1];

			if (ds > surf->extents[0] || dt > surf->extents[1])
				continue;
			/* Store the trace result instead of the colour: the
			 * caller replays InterpolateLightmap() every frame so
			 * lightstyle animation survives a cache hit.
			 * surfidx <0 marks a surface with no lightmap samples
			 * (contributes nothing), matching Ironwail's use of -1
			 * for "hit, but do not interpolate". */
			if (surf->samples)
			{
				cache->surfidx = (int)(surf - cl.worldmodel->surfaces) + 1;
				cache->ds = ds;
				cache->dt = dt;
			}
			else
			{
				cache->surfidx = -1;
			}
			return true; // success
		}
	// go down back side
		return RecursiveLightPointColor (cache, node->children[front >= 0], mid, end);
	}
}

vec3_t			lightcolor;

/*
=============
R_LightPointColor

Samples world lighting at p, leaving the result in the global lightcolor[]
and returning its average.  `cache` may be NULL for one-off samples that are
not tied to a stable position (surface probes, debug dumps); pass an entity's
&e->lightcache to memoize the BSP downtrace across frames.

Ironwail e2f39505.  The cache holds the *trace* (which surface/texel), never
the colour, so lightstyle animation still runs on a hit -- see
InterpolateLightmap.  It is invalidated by movement of >=1 unit on any axis.
=============
*/
float R_LightPointColor (vec3_t p, lightcache_t *cache)
{
	vec3_t		end;
	lightcache_t	scratch;

	if (!cl.worldmodel->lightdata)
	{
		lightcolor[0] = lightcolor[1] = lightcolor[2] = 255.0;
		return 255.0;
	}

	if (!cache)
	{
		scratch.surfidx = 0;
		cache = &scratch;
	}

	lightcolor[0] = lightcolor[1] = lightcolor[2] = 0;

	if (cache->surfidx <= 0	/* no cache, or a surface with no samples */
		|| cache->surfidx > cl.worldmodel->numsurfaces
		|| fabs (cache->pos[0] - p[0]) >= 1.0
		|| fabs (cache->pos[1] - p[1]) >= 1.0
		|| fabs (cache->pos[2] - p[2]) >= 1.0)
	{
		cache->surfidx = 0;
		VectorCopy (p, cache->pos);

		end[0] = p[0];
		end[1] = p[1];
		end[2] = p[2] - 2048;

		RecursiveLightPointColor (cache, cl.worldmodel->nodes, p, end);

		/* lightspot is a side effect of the walk; keep it with the trace
		 * so a cache hit can hand GL_DrawAliasShadow() the same floor
		 * height a fresh trace would have. */
		VectorCopy (lightspot, cache->spot);
	}
	else
	{
		VectorCopy (cache->spot, lightspot);
	}

	if (cache->surfidx > 0)
		InterpolateLightmap (lightcolor, cl.worldmodel->surfaces + cache->surfidx - 1, cache->ds, cache->dt);

	return (lightcolor[0] + lightcolor[1] + lightcolor[2]) / 3.0;
}

/* A local probe samples the four walls and ceiling around a model. The
 * floor is already in lightcolor. Cache the hits, not their colours: a
 * flickering lightstyle must still animate on a stationary model. Keep
 * the cache bounded rather than growing every entity_t by five traces. */
typedef struct
{
	int surfidx, ds, dt;
} probe_hit_t;

static const vec3_t probe_rays[] = {
	{256, 0, 0}, {-256, 0, 0}, {0, 256, 0}, {0, -256, 0}, {0, 0, 256}
};
enum { PROBE_RAYS = sizeof(probe_rays) / sizeof(probe_rays[0]) };

typedef struct
{
	vec3_t pos;
	qboolean valid;
	int count;
	probe_hit_t hits[PROBE_RAYS];
} lightprobe_t;

static lightprobe_t lightprobes[512];

void R_ClearLightProbes (void)
{
	memset (lightprobes, 0, sizeof(lightprobes));
}

float R_AddLightProbe (const vec3_t pos, float ambient)
{
	lightprobe_t *probe;
	vec3_t sum = {0, 0, 0};
	unsigned int key;
	int i;
	float weight;

	if (ambient >= 96 || r_fullbright.integer)
		return ambient;

	/* Only the bucket is quantized. Never share a hit through a wall. */
	key = (int)pos[0] * 73856093u ^ (int)pos[1] * 19349663u ^ (int)pos[2] * 83492791u;
	probe = &lightprobes[key % (sizeof(lightprobes) / sizeof(lightprobes[0]))];
	if (!probe->valid || !VectorCompare (probe->pos, pos))
	{
		probe->valid = true;
		probe->count = 0;
		VectorCopy (pos, probe->pos);
		for (i = 0; i < PROBE_RAYS; i++)
		{
			vec3_t end;
			probe_hit_t *hit = &probe->hits[probe->count];
			VectorAdd (pos, probe_rays[i], end);
			if (R_TraceLightProbe (cl.worldmodel, pos, end, &hit->surfidx, &hit->ds, &hit->dt))
				probe->count++;
		}
	}

	if (!probe->count)
		return ambient;
	for (i = 0; i < probe->count; i++)
	{
		const probe_hit_t *hit = &probe->hits[i];
		InterpolateLightmap (sum, cl.worldmodel->surfaces + hit->surfidx - 1, hit->ds, hit->dt);
	}

	/* Lift only channels darker than their surroundings. Fade the fill
	 * out as the floor brightens, before adding any dynamic lights. */
	weight = 0.3f * (1.0f - ambient / 96.0f);
	for (i = 0; i < 3; i++)
	{
		float delta = sum[i] / probe->count - lightcolor[i];
		if (delta > 0)
			lightcolor[i] += delta * weight;
	}
	return (lightcolor[0] + lightcolor[1] + lightcolor[2]) / 3.0f;
}

