/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Native BSP records, real renderer adapters, frozen pre-port policy. */
#include <assert.h>
#include <setjmp.h>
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
static jmp_buf fatal;
static char message[96];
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

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (message, sizeof(message), fmt, ap);
	va_end (ap);
	longjmp (fatal, 1); /* only ever reached from the frozen C oracle */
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
static size_t vis_bytes;
static int wc_visframe;
static qboolean wc_last_oldskyleaf, wc_last_novis, wc_last_whole_world;
static mleaf_t *wc_last_leaf;
static vec3_t wc_last_origin;
static float wc_last_clip_sq;

qboolean R_WorldCullAvailable (void) { return available; }

static int Rebuild (msurface_t *s)
{
	int i = trace.count++;
	assert (i < FACES);
	trace.call[i].surface = s - faces;
	trace.call[i].entities = cl_numvisedicts;
	return !fail_rebuild;
}

static void R_LightmapRebuildIfDirty (msurface_t *s)
{
	if (!Rebuild (s)) Sys_Error ("Bad lightmap format");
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

#define R_MarkLeaves OriginalMark
#define R_InitEfrags OriginalInit
#include "original.inc"
#undef R_MarkLeaves
#undef R_InitEfrags
#include "../../../hexen2/r_markleaves.inc"

static void Setup (void)
{
	int i, j;
	cl.worldmodel = &world;
	world.nodes = nodes + 1;
	world.leafs = leaves;
	world.numleafs = N;
	world.surfaces = faces;
	for (i = 0; i < 3; i++) models[i].type = i;
	for (i = 0; i < ENTITIES; i++) objects[i].model = &models[i % 3];
#ifdef GLQUAKE
	world.textures = slots;
	for (i = 0; i < 4; i++) infos[i].texture = slots[i] = &textures[i];
#endif
	for (i = 0; i < FACES; i++) {
		faces[i].flags = (i & 1) ? SURF_PLANEBACK : 0;
#ifdef GLQUAKE
		faces[i].texinfo = &infos[(i / 2) % 4];
		if (!(i % 7)) faces[i].flags |= SURF_DRAWTURB;
		if (!(i % 11)) faces[i].flags |= SURF_UNDERWATER;
#endif
	}
	for (i = 1; i < N; i++) {
		mnode_t *node = &nodes[i];
		node->plane = &planes[i];
		node->parent = i == 1 ? NULL : &nodes[i / 2];
		node->firstsurface = (i - 1) * 2;
		node->numsurfaces = 2;
		planes[i].type = i % 6;
		planes[i].normal[0] = 0.75f;
		planes[i].normal[1] = -0.5f;
		planes[i].signbits = 2;
		planes[i].dist = i % 5 - 2;
		for (j = 0; j < 2; j++) {
			int child = i * 2 + j;
			node->children[j] = child < N ? nodes + child : (mnode_t *)&leaves[child - N + 1];
		}
		for (j = 0; j < 3; j++) {
			node->minmaxs[j] = -64;
			node->minmaxs[j + 3] = 64;
		}
	}
	for (i = 0; i < N; i++) {
		mleaf_t *leaf = &leaves[i + 1];
		leaf->contents = !(i % 13) ? CONTENTS_SKY : CONTENTS_EMPTY;
		if (i == 3) leaf->contents = CONTENTS_SOLID;
		leaf->parent = &nodes[(i + N) / 2];
		leaf->efrags = &fragments[i];
		fragments[i].entity = &objects[i % ENTITIES];
		leaf->firstmarksurface = marks[i];
		for (j = (i + N) / 2; j; j /= 2) {
			marks[i][leaf->nummarksurfaces++] = &faces[2 * (j - 1)];
			marks[i][leaf->nummarksurfaces++] = &faces[2 * (j - 1) + 1];
		}
		for (j = 0; j < 3; j++) {
			leaf->minmaxs[j] = (int)(rnd () % 113) - 56;
			leaf->minmaxs[j + 3] = leaf->minmaxs[j] + 8;
		}
	}
}

static void Marking (void)
{
	int i, t, stamp, calls;
	static mleaf_t saved[N + 33];
	static mnode_t parents[N];
#ifdef GLQUAKE
	vis_cache_t cache = {0};
	unsigned int mask[WORDS] = {0};
#endif
	for (t = 0; t < 360; t++) {
		world.numleafs = t < N ? t : N;
		r_oldviewleaf = t <= N || !(t % 19) ? NULL : r_viewleaf;
		r_viewleaf = &leaves[t <= N ? 1 : 1 + t / 11];
		r_novis.integer = t % 7 < 3 ? 0 : -2;
		r_oldskyleaf.integer = (t / 5) % 2;
		r_farclip.value = t % 4 < 2 ? 30 : 512;
		r_origin[0] = t % 3;
#ifdef GLQUAKE
		mirror = !(t % 31);
		r_waterpass = !(t % 13);
#endif
		for (i = 1; i <= N / 8; i++) row[i] = rnd ();
		stamp = r_visframecount;
		lookups = 0;
		OriginalMark ();
		calls = lookups;
		memcpy (saved, leaves, sizeof(leaves));
		memcpy (parents, nodes, sizeof(nodes));
		/* All prior stamps are deliberately stale except on cache hits. */
		if (stamp != r_visframecount) {
			for (i = 0; i < N + 33; i++) if (leaves[i].visframe == r_visframecount) leaves[i].visframe = -1;
			for (i = 0; i < N; i++) if (nodes[i].visframe == r_visframecount) nodes[i].visframe = -1;
		}
		i = r_visframecount;
		r_visframecount = stamp;
		lookups = 0;
		R_MarkLeaves ();
		assert (lookups == calls && r_visframecount == i);
		assert (!memcmp (saved, leaves, sizeof(leaves)) && !memcmp (parents, nodes, sizeof(nodes)));
#ifdef GLQUAKE
		vis_bytes = (world.numleafs / 32 + 1) * sizeof(unsigned int);
		WC_MarkLeaves (&world);
		RenderVis_Mask (&cache, leaves, world.numleafs, world.nodes->minmaxs, r_origin,
			r_farclip.value, r_visframecount, r_novis.integer, r_oldskyleaf.integer, wc_last_leaf, mask);
		assert (!memcmp (mask, vis_bits, vis_bytes));
		assert (cache.visframe == wc_visframe && cache.novis == (int)wc_last_novis &&
			cache.oldsky == (int)wc_last_oldskyleaf && cache.whole_world == (int)wc_last_whole_world &&
			cache.clip_sq == wc_last_clip_sq && VectorCompare (cache.origin, wc_last_origin));
		wc_last_leaf = r_viewleaf;
#endif
	}
	world.numleafs = N - 1;
	OriginalInit ();
	memcpy (saved, leaves, sizeof(leaves));
	for (i = 1; i <= N; i++) leaves[i].efrags = &fragments[i - 1];
	R_InitEfrags ();
	assert (!memcmp (saved, leaves, sizeof(leaves)));
	for (i = 1; i <= N; i++) leaves[i].efrags = &fragments[i - 1];
	world.numleafs = N;
}

static void Frustum (void)
{
	int t, j;
	mplane_t out[4] = {0};
	float b[6];
#ifdef GLQUAKE
	vec3_t vpn = {0,1,0}, vright = {1,0,0}, vup = {0,0,1};
	for (t = 0; t < 1024; t++) {
		available = t & 1;
		r_gpucull.integer = t & 2;
		lm_atlas_enabled = t & 4;
		lm_atlas_texture = t & 8;
		r_drawworld.integer = t & 16;
		mirror = t & 32;
		r_waterpass = t & 64;
		mirrortexturenum = t & 128 ? 0 : -1;
		r_mirroralpha.value = t & 256 ? 1 : 0.5f;
		gl_cull.integer = t & 512;
		assert (WorldPass () == RenderVis_WorldPass (available, r_gpucull.integer,
			lm_atlas_enabled, lm_atlas_texture, r_drawworld.integer, mirror, r_waterpass,
			mirrortexturenum, r_mirroralpha.value, gl_cull.integer));
	}
#else
	clipplane_t clips[4] = {0};
	int storage[24], *index[4];
	currententity = objects;
	vpn[1] = vright[0] = vup[2] = 1;
	for (j = 1; j < N; j++) nodes[j].visframe = r_visframecount;
#endif
	for (t = 0; t < 1024; t++) {
		for (j = 0; j < 3; j++) {
			b[j] = (int)(rnd () % 23) - 11;
			b[j + 3] = b[j] + t % 7;
			modelorg[j] = (int)(rnd () % 16) - 8;
		}
#ifdef GLQUAKE
		float x = t % 3 ? 45 + rnd () % 100 : 90, y = 40 + rnd () % 70;
		R_BuildFrustum (modelorg, vpn, vright, vup, x, y, frustum);
		RenderVis_BuildFrustum (modelorg, vpn, vright, vup, x, y, out);
		assert (!memcmp (out, frustum, sizeof(out)));
		assert ((int)R_CullBox (b, b+3) == RenderVis_CullBox (out, b, b+3));
#else
		xOrigin = 0.25f + (t % 7) / 12.0f;
		yOrigin = 0.33f;
		r_refdef.horizontalFieldOfView = 0.8f + (t % 45) / 17.0f;
		verticalFieldOfView = 1.1f;
		ScreenEdges ();
		RenderVis_ScreenEdges (xOrigin, yOrigin, r_refdef.horizontalFieldOfView, verticalFieldOfView, out);
		assert (!memcmp (out, screenedge, sizeof(out)));
		R_TransformFrustum ();
		RenderVis_TransformFrustum (out, modelorg, vpn, vright, vup, clips);
		assert (!memcmp (clips, view_clipplanes, sizeof(clips)));
		R_SetUpFrustumIndexes ();
		RenderVis_FrustumIndexes (clips, storage, index);
		assert (!memcmp (storage, r_frustum_indexes, sizeof(storage)));
		currententity->angles[0] = t % 2;
		world.radius = t % 9;
		assert (R_BmodelCheckBBox (&world, b) == RenderVis_Bmodel (clips, index, b,
			currententity->angles, currententity->origin, world.radius));
		VectorCopy (b, r_emins);
		VectorCopy ((b + 3), r_emaxs);
		r_pefragtopnode = NULL;
		R_SplitEntityOnNode2 (world.nodes);
		assert (r_pefragtopnode == RenderVis_TopNode (world.nodes, r_visframecount, b, BoxOnPlaneSide));
#endif
	}
}

static int Submit (int rust)
{
	int bad = 0, code;
	const vis_world_t w = VIS_WORLD (&world, r_farclip.value);
#ifdef GLQUAKE
	const vis_gl_t gl = VIS_GL (&world, Rebuild);
	if (rust) code = RenderVis_WalkGL (&w, world.nodes, frustum, &gl, &bad);
	else { R_RecursiveWorldNode (world.nodes); return VIS_OK; }
#else
	if (rust) code = RenderVis_WalkSoft (&w, world.nodes, view_clipplanes, pfrustum_indexes,
		r_drawworld.integer, cl.maxclients, &r_currentkey, R_RenderFace, &bad);
	else { R_RecursiveWorldNode (world.nodes, 15, r_drawworld.integer || cl.maxclients > 1); return VIS_OK; }
#endif
	if (code == VIS_BAD_ENTITY) assert (bad == 74);
	return code;
}

static void Reset (int t)
{
	int i;
	cl_numvisedicts = t % 17 == 1 ? MAX_VISEDICTS - 1 : 0;
	for (i = 0; i < ENTITIES; i++) objects[i].visframe = (i + t) % 11 ? 0 : r_framecount;
	for (i = 1; i <= N; i++) leaves[i].key = -1;
	for (i = 0; i < FACES; i++) {
		faces[i].visframe = 0;
#ifdef GLQUAKE
		faces[i].texturechain = NULL;
#endif
	}
#ifdef GLQUAKE
	for (i = 0; i < 4; i++) textures[i].texturechain = NULL;
#else
	r_currentkey = 51;
#endif
	memset (&trace, 0, sizeof(trace));
}

static void Walks (void)
{
	int t, i, count;
	static typeof(trace) expected;
	static msurface_t saved[FACES];
	static entity_t *visible[ENTITIES];
	int stamps[ENTITIES], keys[N];
#ifdef GLQUAKE
	texture_t heads[4];
#else
	int key;
#endif
	for (t = 0; t < 250; t++) {
		int first = t % 17 == 1 ? MAX_VISEDICTS - 1 : 0;
		r_framecount++;
		r_farclip.value = t % 3 ? 200 : 26;
		r_oldskyleaf.integer = t % 2;
		r_drawworld.integer = t % 4 < 2;
		cl.maxclients = t % 5 == 0 ? 2 : 1;
		for (i = 0; i < 3; i++) r_origin[i] = modelorg[i] = (int)(rnd () % 13) - 6;
		modelorg[1] = planes[1].dist + (t % 9 - 4) * 0.005f;
		for (i = 1; i <= N; i++) {
			leaves[i].visframe = rnd () % 5 ? r_visframecount : 0;
			if (i < N) nodes[i].visframe = i < 5 || rnd () % 7 ? r_visframecount : 0;
		}
#ifdef GLQUAKE
		mirror = t % 3 == 1;
		mirrortexturenum = mirror ? t % 4 : -1;
#else
		for (i = 0; i < 4; i++) view_clipplanes[i].dist = (t % (i + 2)) ? -100 : -12;
#endif
		Reset (t);
		Submit (0);
		expected = trace;
		memcpy (saved, faces, sizeof(saved));
		for (i = 1; i <= N; i++) keys[i - 1] = leaves[i].key;
		for (i = 0; i < ENTITIES; i++) stamps[i] = objects[i].visframe;
		count = cl_numvisedicts - first;
		assert (count <= ENTITIES);
		memcpy (visible, cl_visedicts + first, count * sizeof(*visible));
#ifdef GLQUAKE
		memcpy (heads, textures, sizeof(heads));
#else
		key = r_currentkey;
#endif
		Reset (t);
		assert (Submit (1) == VIS_OK);
		assert (!memcmp (&expected, &trace, sizeof(trace)) && !memcmp (saved, faces, sizeof(saved)));
		assert (count == cl_numvisedicts - first && !memcmp (visible, cl_visedicts + first, count * sizeof(*visible)));
		for (i = 1; i <= N; i++) assert (keys[i - 1] == leaves[i].key);
		for (i = 0; i < ENTITIES; i++) assert (stamps[i] == objects[i].visframe);
#ifdef GLQUAKE
		assert (!memcmp (heads, textures, sizeof(heads)));
#else
		assert (key == r_currentkey);
#endif
	}
}

static void Full (void)
{
	int i;
	r_farclip.value = 512;
	r_oldskyleaf.integer = r_drawworld.integer = 1;
	r_novis.integer = 0;
	r_viewleaf = &leaves[1];
	r_oldviewleaf = NULL;
	memset (row, 0xff, sizeof(row));
#ifdef GLQUAKE
	mirror = r_waterpass = 0;
	for (i = 0; i < 4; i++) frustum[i].dist = -256;
#else
	for (i = 0; i < 4; i++) view_clipplanes[i].dist = -256;
#endif
	R_MarkLeaves ();
}

static void Failure (int code)
{
	Reset (0);
	if (!setjmp (fatal)) {
		Submit (0);
		abort ();
	}
	if (code == VIS_BAD_ENTITY) assert (strstr (message, "R_StoreEfrags: Bad entity type 74"));
	else assert (!strcmp (message, "Bad lightmap format"));
	int calls = trace.count, seen = cl_numvisedicts;
	Reset (0);
	assert (Submit (1) == code && trace.count == calls && cl_numvisedicts == seen);
}

/* Compare the same changing views, excluding setup and allocation. */
static double Bench (int rust, int marking)
{
	const int runs = 2500;
	clock_t start = clock ();
	for (int i = 0; i < runs; i++) {
		if (marking) {
			if (rust) R_MarkLeaves (); else OriginalMark ();
		} else {
			modelorg[0] = (i % 9) - 4;
			trace.count = cl_numvisedicts = 0;
			r_framecount++;
#ifdef GLQUAKE
			for (int j = 0; j < 4; j++) textures[j].texturechain = NULL;
#else
			r_currentkey = 0;
#endif
			assert (Submit (rust) == VIS_OK);
		}
	}
	return (clock () - start) * 1e9 / (CLOCKS_PER_SEC * (double)runs);
}

int main (void)
{
	Setup ();
	Marking ();
	Frustum ();
	Walks ();
	Full ();
	models[0].type = (modtype_t)74;
	Failure (VIS_BAD_ENTITY);
	models[0].type = mod_brush;
#ifdef GLQUAKE
	fail_rebuild = 1;
	Failure (VIS_BAD_LIGHTMAP);
	fail_rebuild = 0;
#endif
	for (int marking = 1; marking >= 0; --marking) {
		int within = 0;
		for (int i = 0; i < 3; i++) {
			double c = Bench (0, marking), port = Bench (1, marking);
			printf ("%d leaves, %s ns/pass C/Rust: %.0f/%.0f\n", N, marking ? "PVS" : "BSP", c, port);
			within += c > 0 && port > 0 && port <= 1.5 * c;
		}
		if (within < 2) {
			fprintf (stderr, "FAIL: %s over 1.5x C budget\n", marking ? "PVS" : "BSP");
			return 1;
		}
	}
	return 0;
}
