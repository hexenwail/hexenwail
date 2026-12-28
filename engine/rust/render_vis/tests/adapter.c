/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Exercise the engine archive with native structures, offsets and callbacks.
 * No archived visibility code is compiled into this executable. */
#include "world.inc"
#include "../../../hexen2/r_markleaves.inc"

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	abort ();
}

#ifdef GLQUAKE
static void Mask (void)
{
	RenderVis_Mask (&cache, leaves, world.numleafs, world.nodes->minmaxs, r_origin,
		r_farclip.value, r_visframecount, r_novis.integer, r_oldskyleaf.integer,
		wc_last_leaf, vis_bits);
}

static int WorldPass (void)
{
	return RenderVis_WorldPass (available, r_gpucull.integer, lm_atlas_enabled,
		lm_atlas_texture, r_drawworld.integer, mirror, r_waterpass,
		mirrortexturenum, r_mirroralpha.value, gl_cull.integer);
}

#define R_BuildFrustum RenderVis_BuildFrustum
#define R_CullBox(mins, maxs) RenderVis_CullBox (frustum, mins, maxs)
#else
static void ScreenEdges (void)
{
	RenderVis_ScreenEdges (xOrigin, yOrigin, r_refdef.horizontalFieldOfView,
		verticalFieldOfView, screenedge);
}

void R_TransformFrustum (void)
{
	RenderVis_TransformFrustum (screenedge, modelorg, vpn, vright, vup, view_clipplanes);
}

static void R_SetUpFrustumIndexes (void)
{
	RenderVis_FrustumIndexes (view_clipplanes, r_frustum_indexes, pfrustum_indexes);
}

static int Bmodel (float *bounds)
{
	return RenderVis_Bmodel (view_clipplanes, pfrustum_indexes, bounds,
		currententity->angles, currententity->origin, world.radius);
}

static mnode_t *TopNode (float *bounds)
{
	return RenderVis_TopNode (world.nodes, r_visframecount, bounds, BoxOnPlaneSide);
}
#endif

static int Submit (void)
{
	int bad = 0;
	const vis_world_t w = VIS_WORLD (&world, r_farclip.value);
#ifdef GLQUAKE
	const vis_gl_t gl = VIS_GL (&world, Rebuild, NULL, 0);
	int code = RenderVis_WalkGL (&w, world.nodes, frustum, &gl, &bad);
#else
	int code = RenderVis_WalkSoft (&w, world.nodes, view_clipplanes, pfrustum_indexes,
		r_drawworld.integer, cl.maxclients, &r_currentkey, R_RenderFace, &bad);
#endif
	if (code == VIS_BAD_ENTITY) assert (bad == 74);
	return code;
}

#define Failure Submit
#include "sweeps.inc"
