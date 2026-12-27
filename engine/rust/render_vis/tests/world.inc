/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Shared native BSP records and renderer callbacks. */
#include <assert.h>
#include <inttypes.h>
#include <time.h>
#include "../../../hexen2/quakedef.h"
#ifndef GLQUAKE
#include "../../../h2shared/r_local.h"
#endif
#include "../../../hexen2/render_vis.h"

enum { N = 256, FACES = 2 * (N - 1), ENTITIES = 32, WORDS = N / 32 + 1 };
client_state_t cl;
cvar_t r_novis, r_oldskyleaf, r_farclip, r_drawworld;
vec3_t modelorg, r_origin;
int r_framecount, r_visframecount, cl_numvisedicts;
entity_t *cl_visedicts[MAX_VISEDICTS];
mleaf_t *r_viewleaf, *r_oldviewleaf;
static qmodel_t world, models[3];
static entity_t objects[ENTITIES];
static mnode_t nodes[N];
static mplane_t planes[N];
static mleaf_t leaves[N + 33];
static msurface_t faces[FACES], *marks[N][16];
static efrag_t fragments[N];
static byte row[N / 8 + 1];
static int lookups;
static struct {
	int count;
	struct { int surface, flags, key, entities; } call[FACES];
} trace;

static unsigned seed = 0x5ab056;
static unsigned rnd (void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	assert (leaf == r_viewleaf && model == &world);
	lookups++;
	return row + 1; /* deliberately unaligned */
}

#ifdef GLQUAKE
qboolean mirror, r_waterpass, lm_atlas_enabled;
int mirrortexturenum;
GLuint lm_atlas_texture;
cvar_t gl_cull, r_mirroralpha, r_gpucull;
mplane_t frustum[4];
static int available, fail_rebuild;
static texture_t textures[4], *slots[4];
static mtexinfo_t infos[4];
static unsigned int vis_bits[WORDS];
static mleaf_t *wc_last_leaf;
static vis_cache_t cache;

static int Rebuild (msurface_t *s)
{
	int i = trace.count++;
	assert (i < FACES);
	trace.call[i].surface = s - faces;
	trace.call[i].entities = cl_numvisedicts;
	return !fail_rebuild;
}
#else
mplane_t screenedge[4];
clipplane_t view_clipplanes[4];
int r_frustum_indexes[24], *pfrustum_indexes[4], r_currentkey;
vec3_t vright, vup, vpn, r_emins, r_emaxs;
mnode_t *r_pefragtopnode;
entity_t *currententity;
refdef_t r_refdef;
float xOrigin, yOrigin, verticalFieldOfView;

void R_RenderFace (msurface_t *s, int flags)
{
	int i = trace.count++;
	assert (i < FACES);
	trace.call[i].surface = s - faces;
	trace.call[i].flags = flags;
	trace.call[i].key = r_currentkey;
	trace.call[i].entities = cl_numvisedicts;
}
#endif
