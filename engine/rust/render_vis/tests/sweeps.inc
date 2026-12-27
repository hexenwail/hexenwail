/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Identical seeded inputs and observation format for two separate executables.
 * Each record covers up to 16 consecutive cases. Feed exact IEEE float bits,
 * integer fields and stable array indices (never addresses) to FNV-1a. */

static uint64_t digest = UINT64_C(14695981039346656037);

static void Word (uint32_t value)
{
	for (int i = 0; i < 4; i++) {
		digest = (digest ^ (value & 255)) * UINT64_C(1099511628211);
		value >>= 8;
	}
}

static void Float (float value)
{
	uint32_t bits;
	memcpy (&bits, &value, sizeof(bits));
	Word (bits);
}

static void Record (const char *kind, int end, int total)
{
	if (end % 16 && end != total) return;
	printf ("%s %d %016" PRIx64 "\n", kind, end, digest);
	digest = UINT64_C(14695981039346656037);
}

static void Planes (const mplane_t *planes_out)
{
	for (int i = 0; i < 4; i++) {
		const mplane_t *p = &planes_out[i];
		for (int j = 0; j < 3; j++) Float (p->normal[j]);
		Float (p->dist);
		for (size_t j = 16; j < sizeof(*p); j++) Word (((const byte *)p)[j]);
	}
}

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
	int i, t;
	static mleaf_t saved[N + 33];
	static mnode_t parents[N];
	memcpy (saved, leaves, sizeof(leaves));
	memcpy (parents, nodes, sizeof(nodes));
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
		lookups = 0;
		R_MarkLeaves ();
		Word (lookups);
		Word (r_visframecount);
		for (i = 0; i < N + 33; i++) Word (saved[i].visframe = leaves[i].visframe);
		for (i = 0; i < N; i++) Word (parents[i].visframe = nodes[i].visframe);
		assert (!memcmp (saved, leaves, sizeof(leaves)) && !memcmp (parents, nodes, sizeof(nodes)));
#ifdef GLQUAKE
		Mask ();
		for (i = 0; i <= world.numleafs / 32; i++) Word (vis_bits[i]);
		Word (cache.visframe);
		Word (cache.novis);
		Word (cache.oldsky);
		Word (cache.whole_world);
		for (i = 0; i < 3; i++) Float (cache.origin[i]);
		Float (cache.clip_sq);
		wc_last_leaf = r_viewleaf;
#endif
		Record ("mark", t + 1, 360);
	}
	world.numleafs = N - 1;
	R_InitEfrags ();
	for (i = 0; i < N + 33; i++) {
		Word (leaves[i].efrags != NULL);
		if (!leaves[i].efrags) saved[i].efrags = NULL;
	}
	Record ("init", 1, 1);
	assert (!memcmp (saved, leaves, sizeof(leaves)));
	for (i = 1; i <= N; i++) leaves[i].efrags = &fragments[i - 1];
	world.numleafs = N;
}

static void Frustum (void)
{
	int t, j;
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
		Word (WorldPass ());
		Record ("pass", t + 1, 1024);
	}
#else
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
		Planes (frustum);
		Word (R_CullBox (b, b+3));
#else
		xOrigin = 0.25f + (t % 7) / 12.0f;
		yOrigin = 0.33f;
		r_refdef.horizontalFieldOfView = 0.8f + (t % 45) / 17.0f;
		verticalFieldOfView = 1.1f;
		ScreenEdges ();
		Planes (screenedge);
		R_TransformFrustum ();
		for (j = 0; j < 4; j++) {
			clipplane_t *p = &view_clipplanes[j];
			for (int k = 0; k < 3; k++) Float (p->normal[k]);
			Float (p->dist);
			for (size_t k = 16; k < sizeof(*p); k++) assert (((byte *)p)[k] == 0);
		}
		R_SetUpFrustumIndexes ();
		for (j = 0; j < 24; j++) Word (r_frustum_indexes[j]);
		for (j = 0; j < 4; j++) assert (pfrustum_indexes[j] == r_frustum_indexes + 6 * j);
		currententity->angles[0] = t % 2;
		world.radius = t % 9;
		Word (Bmodel (b));
		mnode_t *top = TopNode (b);
		Word (!top ? 0 : top->contents < 0 ? N + ((mleaf_t *)top - leaves) : top - nodes);
#endif
		Record ("frustum", t + 1, 1024);
	}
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
	static msurface_t saved[FACES];
#ifdef GLQUAKE
	texture_t heads[4];
	memcpy (heads, textures, sizeof(heads));
#endif
	memcpy (saved, faces, sizeof(saved));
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
		assert (Submit () == VIS_OK);
		Word (trace.count);
		for (i = 0; i < trace.count; i++) {
			Word (trace.call[i].surface);
			Word (trace.call[i].flags);
			Word (trace.call[i].key);
			Word (trace.call[i].entities);
		}
		for (i = 0; i < FACES; i++) {
			Word (saved[i].visframe = faces[i].visframe);
#ifdef GLQUAKE
			saved[i].texturechain = faces[i].texturechain;
			Word (faces[i].texturechain ? 1 + (faces[i].texturechain - faces) : 0);
#endif
		}
		assert (!memcmp (saved, faces, sizeof(saved)));
		count = cl_numvisedicts - first;
		assert (count >= 0 && count <= ENTITIES && cl_numvisedicts <= MAX_VISEDICTS);
		Word (count);
		for (i = first; i < cl_numvisedicts; i++) Word (cl_visedicts[i] - objects);
		for (i = 1; i <= N; i++) Word (leaves[i].key);
		for (i = 0; i < ENTITIES; i++) Word (objects[i].visframe);
#ifdef GLQUAKE
		for (i = 0; i < 4; i++) {
			heads[i].texturechain = textures[i].texturechain;
			Word (textures[i].texturechain ? 1 + (textures[i].texturechain - faces) : 0);
		}
		assert (!memcmp (heads, textures, sizeof(heads)));
#else
		Word (r_currentkey);
#endif
		Record ("walk", t + 1, 250);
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

static void CheckFailure (int code)
{
	Reset (0);
	int status = Failure ();
	assert (status == code);
	Word (status);
	Word (trace.count);
	Word (cl_numvisedicts);
	Record ("failure", code, code);
}

/* Compare the same changing views, excluding setup and allocation. */
static double Bench (int marking)
{
	const int runs = 2500;
	clock_t start = clock ();
	for (int i = 0; i < runs; i++) {
		if (marking) {
			R_MarkLeaves ();
		} else {
			modelorg[0] = (i % 9) - 4;
			trace.count = cl_numvisedicts = 0;
			r_framecount++;
#ifdef GLQUAKE
			for (int j = 0; j < 4; j++) textures[j].texturechain = NULL;
#else
			r_currentkey = 0;
#endif
			assert (Submit () == VIS_OK);
		}
	}
	return (clock () - start) * 1e9 / (CLOCKS_PER_SEC * (double)runs);
}

int main (int argc, char **argv)
{
	Setup ();
	Marking ();
	Frustum ();
	Walks ();
	Full ();
	models[0].type = (modtype_t)74;
	CheckFailure (VIS_BAD_ENTITY);
	models[0].type = mod_brush;
#ifdef GLQUAKE
	fail_rebuild = 1;
	CheckFailure (VIS_BAD_LIGHTMAP);
	fail_rebuild = 0;
#endif
	if (argc == 2) {
		FILE *times = fopen (argv[1], "w");
		assert (times);
		for (int marking = 1; marking >= 0; --marking)
			for (int i = 0; i < 3; i++)
				fprintf (times, "%s %.17g\n", marking ? "PVS" : "BSP", Bench (marking));
		assert (!fclose (times));
	}
	return 0;
}
