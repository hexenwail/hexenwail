/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Only the pre-port renderer policy is linked in this executable. */
#include <setjmp.h>
#include "world.inc"

static jmp_buf fatal;
static char message[96];

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (message, sizeof(message), fmt, ap);
	va_end (ap);
	longjmp (fatal, 1);
}

#ifdef GLQUAKE
static size_t vis_bytes;
static int wc_visframe;
static qboolean wc_last_oldskyleaf, wc_last_novis, wc_last_whole_world;
static vec3_t wc_last_origin;
static float wc_last_clip_sq;

qboolean R_WorldCullAvailable (void) { return available; }

static void R_LightmapRebuildIfDirty (msurface_t *s)
{
	if (!Rebuild (s)) Sys_Error ("Bad lightmap format");
}
#endif

#include "original.inc"

#ifdef GLQUAKE
static void Mask (void)
{
	vis_bytes = (world.numleafs / 32 + 1) * sizeof(unsigned int);
	WC_MarkLeaves (&world);
	cache.visframe = wc_visframe;
	cache.novis = wc_last_novis;
	cache.oldsky = wc_last_oldskyleaf;
	cache.whole_world = wc_last_whole_world;
	cache.clip_sq = wc_last_clip_sq;
	VectorCopy (wc_last_origin, cache.origin);
}
#else
static int Bmodel (float *bounds)
{
	return R_BmodelCheckBBox (&world, bounds);
}

static mnode_t *TopNode (float *bounds)
{
	VectorCopy (bounds, r_emins);
	VectorCopy ((bounds + 3), r_emaxs);
	r_pefragtopnode = NULL;
	R_SplitEntityOnNode2 (world.nodes);
	return r_pefragtopnode;
}
#endif

static int Submit (void)
{
#ifdef GLQUAKE
	R_RecursiveWorldNode (world.nodes);
#else
	R_RecursiveWorldNode (world.nodes, 15, r_drawworld.integer || cl.maxclients > 1);
#endif
	return VIS_OK;
}

static int Failure (void)
{
	if (!setjmp (fatal)) {
		Submit ();
		abort ();
	}
	if (strstr (message, "R_StoreEfrags: Bad entity type 74")) return VIS_BAD_ENTITY;
	assert (!strcmp (message, "Bad lightmap format"));
	return VIS_BAD_LIGHTMAP;
}

#include "sweeps.inc"
