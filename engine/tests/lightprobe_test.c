/* Probe real BSP node, surface and display-polygon layouts without a GL context. */
#include "../h2shared/gl_rlight.c"

client_state_t cl;
cvar_t r_fullbright;
int d_lightstylevalue[256];

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf (stderr, "%d: %s\n", __LINE__, #c); failures++; } } while (0)

static qmodel_t world;
static mnode_t nodes[3], air = {.contents = CONTENTS_EMPTY}, solid = {.contents = CONTENTS_SOLID};
static msurface_t faces[2];
static glpoly_t polys[3];
static mtexinfo_t tex = {.vecs = {{1,0,0,-16}, {0,1,0,16}}};
static mplane_t ground = {.normal = {0,0,1}, .type = PLANE_Z};
static mplane_t raised = {.normal = {0,0,1}, .type = PLANE_Z, .dist = 4};
static const vec3_t floor_quad[] = {{0,0,0}, {0,16,0}, {16,16,0}, {16,0,0}};
static const vec3_t step_quad[] = {{0,0,4}, {0,16,4}, {16,16,4}, {16,0,4}};
static byte samples[2 * 2 * 3];
static int index1, ds, dt;

static void Polygon (glpoly_t *poly, const vec3_t *points, int count)
{
	int i, j;
	poly->numverts = count;
	VectorCopy (points[0], poly->mins);
	VectorCopy (points[0], poly->maxs);
	for (i = 0; i < count; i++)
	{
		VectorCopy (points[i], poly->verts[i]);
		for (j = 0; j < 3; j++)
		{
			if (points[i][j] < poly->mins[j]) poly->mins[j] = points[i][j];
			if (points[i][j] > poly->maxs[j]) poly->maxs[j] = points[i][j];
		}
	}
}

static void InitWorld (void)
{
	int i;
	memset (nodes, 0, sizeof(nodes));
	memset (faces, 0, sizeof(faces));
	memset (polys, 0, sizeof(polys));
	world.nodes = nodes;
	world.surfaces = faces;
	world.firstmodelsurface = 0;
	world.numsurfaces = world.nummodelsurfaces = 2;
	world.lightdata = samples;
	for (i = 0; i < 2; i++)
	{
		nodes[i].plane = faces[i].plane = i ? &raised : &ground;
		nodes[i].children[0] = nodes[i].children[1] = &air;
		nodes[i].firstsurface = i;
		nodes[i].numsurfaces = 1;
		faces[i].texinfo = &tex;
		faces[i].texturemins[0] = -16;
		faces[i].texturemins[1] = 16;
		faces[i].extents[0] = faces[i].extents[1] = 16;
		faces[i].samples = samples;
		faces[i].styles[1] = 255;
		faces[i].polys = &polys[i];
		Polygon (&polys[i], i ? step_quad : floor_quad, 4);
	}
}

static qboolean Trace (const vec3_t start, const vec3_t end)
{
	return R_TraceLightProbe (&world, start, end, &index1, &ds, &dt);
}

static void LimitsAndCoordinates (void)
{
	const vec3_t start = {3.5f,7.5f,8}, end = {3.5f,7.5f,-8}, limit = {3.5f,7.5f,0};
	const vec3_t corner = {16,16,8}, below = {16,16,-8};
	InitWorld ();
	nodes[0].children[1] = &solid;
	CHECK (Trace (start, end));
	CHECK (index1 == 1 && ds == 4 && dt == 7); /* truncate -12.5 before subtracting -16 */
	CHECK (!Trace (start, limit) && index1 == 0);
	CHECK (!Trace (start, start));
	CHECK (!Trace (end, start));
	CHECK (Trace (corner, below));
	CHECK (ds == 16 && dt == 16);
	faces[0].texturemins[0] = 0;
	CHECK (!Trace (start, end));
	faces[0].texturemins[0] = -16;
	faces[0].extents[1] = 0;
	CHECK (!Trace (start, end));
}

static void AngledAndBackFacing (void)
{
	const vec3_t ramp[] = {{0,0,0}, {0,16,0}, {16,16,-12}, {16,0,-12}};
	mplane_t slope = {.normal = {0.6f,0,0.8f}, .type = PLANE_ANYZ};
	const vec3_t high = {8,1,2}, low = {8,10,-14};
	const vec3_t wall[] = {{8,0,0}, {8,16,0}, {8,16,16}, {8,0,16}};
	mplane_t x8 = {.normal = {1,0,0}, .type = PLANE_X, .dist = 8};
	mtexinfo_t yz = {.vecs = {{0,1,0,-16}, {0,0,1,16}}};
	const vec3_t left = {0,2,4}, right = {16,8,14}, on_wall = {8,5,9};
	InitWorld ();
	nodes[0].plane = faces[0].plane = &slope;
	Polygon (&polys[0], ramp, 4);
	CHECK (Trace (high, low));
	CHECK (ds == 8 && dt == 5);
	CHECK (!Trace (low, high));

	nodes[0].plane = faces[0].plane = &x8;
	faces[0].flags = SURF_PLANEBACK;
	faces[0].texinfo = &yz;
	Polygon (&polys[0], wall, 4);
	CHECK (Trace (left, right));
	CHECK (ds == 5 && dt == 9);
	CHECK (!Trace (left, on_wall));
	CHECK (!Trace (right, left));
}

static void OrderedCrossings (void)
{
	const vec3_t start = {4,4,8}, end = {12,4,-8};
	mplane_t split = {.normal = {0,0,1}, .type = PLANE_Z, .dist = 6};
	InitWorld ();
	/* Cross a bare partition, then a near child before its parent's floor. */
	world.nodes = &nodes[2];
	nodes[2].plane = &split;
	nodes[2].children[0] = &air;
	nodes[2].children[1] = &nodes[0];
	nodes[0].children[0] = &nodes[1];
	CHECK (Trace (start, end));
	CHECK (index1 == 2 && ds == 6 && dt == 4);

	/* The top triangle covers x <= y. Its bounding box and lightmap cover
	 * the entire square, but the ray should pass through the opening. */
	Polygon (&polys[1], step_quad, 3);
	CHECK (Trace (start, end));
	CHECK (index1 == 1 && ds == 8 && dt == 4);
	nodes[1].children[1] = &solid;
	CHECK (!Trace (start, end));
	nodes[1].children[1] = &air;
	world.nummodelsurfaces = 1;
	Polygon (&polys[1], step_quad, 4); /* an inline brush shares the array */
	CHECK (Trace (start, end) && index1 == 1);
	world.firstmodelsurface = 1;
	nodes[1].numsurfaces = 0;
	CHECK (!Trace (start, end));
}

static void Occlusion (void)
{
	static const int flags[] = {SURF_DRAWSKY, SURF_DRAWTURB, SURF_DRAWTILED};
	const vec3_t start = {12,4,8}, end = {12,4,-8};
	const vec3_t other_half[] = {{0,0,4}, {16,16,4}, {16,0,4}};
	mnode_t sky = {.contents = CONTENTS_SKY};
	size_t i;
	InitWorld ();
	nodes[0].children[0] = &nodes[1];
	/* The blocker is the second piece of a subdivided surface. */
	Polygon (&polys[1], step_quad, 3);
	Polygon (&polys[2], other_half, 3);
	polys[1].next = &polys[2];
	for (i = 0; i < sizeof(flags)/sizeof(flags[0]); i++)
	{
		faces[1].flags = flags[i];
		CHECK (!Trace (start, end));
	}
	faces[1].flags = 0;
	faces[1].samples = NULL;
	CHECK (!Trace (start, end));
	faces[1].samples = samples;
	faces[1].styles[0] = 255;
	CHECK (!Trace (start, end));
	faces[1].styles[0] = 0;
	nodes[1].children[0] = &sky;
	CHECK (!Trace (start, end));
	nodes[1].children[0] = &solid;
	CHECK (!Trace (start, end));
}

static void IndirectColour (void)
{
	const vec3_t corner = {16,16,-8}, centre = {8,8,-8};
	InitWorld ();
	cl.worldmodel = &world;
	faces[0].flags = SURF_PLANEBACK;
	/* Only the last luxel of the ceiling is lit. Its four-tap sample
	 * must not reach into another style or beyond the allocation. */
	samples[9] = 200;
	samples[10] = 100;
	d_lightstylevalue[0] = 256;
	VectorClear (lightcolor);
	CHECK (fabsf (R_AddLightProbe (corner, 0) - 30) < 0.001f);
	CHECK (fabsf (lightcolor[0] - 60) < 0.001f && lightcolor[2] == 0);

	/* Same ceiling and style, different floor colour and fill weight. */
	lightcolor[0] = lightcolor[1] = lightcolor[2] = 48;
	CHECK (fabsf (R_AddLightProbe (corner, 48) - 58.2f) < 0.001f);

	/* A cache hit must use the current style, not last frame's RGB. */
	d_lightstylevalue[0] = 128;
	VectorClear (lightcolor);
	CHECK (fabsf (R_AddLightProbe (corner, 0) - 15) < 0.001f);
	d_lightstylevalue[0] = 256;
	VectorClear (lightcolor);
	CHECK (fabsf (R_AddLightProbe (centre, 0) - 7.5f) < 0.001f);

	/* A switchable second layer can change without the base style. */
	{
		static byte layers[2 * sizeof(samples)];
		R_ClearLightProbes ();
		memset (layers, 100, sizeof(layers));
		faces[0].samples = layers;
		faces[0].styles[1] = 7;
		faces[0].styles[2] = 255;
		d_lightstylevalue[7] = 0;
		VectorClear (lightcolor);
		CHECK (fabsf (R_AddLightProbe (centre, 0) - 30) < 0.001f);
		d_lightstylevalue[7] = 256;
		VectorClear (lightcolor);
		CHECK (fabsf (R_AddLightProbe (centre, 0) - 60) < 0.001f);
	}

	/* A bright floor needs no fill. A new map at the same position
	 * must not inherit a previous map's ceiling hit. */
	lightcolor[0] = lightcolor[1] = lightcolor[2] = 100;
	CHECK (R_AddLightProbe (corner, 100) == 100 && lightcolor[0] == 100);
	R_ClearLightProbes ();
	faces[0].samples = NULL;
	VectorClear (lightcolor);
	CHECK (R_AddLightProbe (centre, 0) == 0);
}

static void StyledColour (void)
{
	static byte layers[] = {
		15,231,45, 199,7,200, 80,137,146, 73,16,9,
		236,39,67, 64,185,92, 217,217,108, 80,71,239
	};
	vec3_t p = {5,11,8};
	lightcache_t cache = {0};
	InitWorld ();
	cl.worldmodel = &world;
	faces[0].samples = layers;

	/* Fractional style scales truncate per tap, before each row is
	 * interpolated. A falling gradient rounds down, not toward zero. */
	d_lightstylevalue[0] = 165;
	R_LightPointColor (p, &cache);
	CHECK (lightcolor[0] == 48 && lightcolor[1] == 75 && lightcolor[2] == 63);
	d_lightstylevalue[0] = -165;
	R_LightPointColor (p, &cache);
	CHECK (lightcolor[0] == -50 && lightcolor[1] == -77 && lightcolor[2] == -65);

	/* Style additions truncate the sum, not the incoming term. */
	faces[0].styles[1] = 1;
	faces[0].styles[2] = 255;
	d_lightstylevalue[0] = 165;
	d_lightstylevalue[1] = 264;
	R_LightPointColor (p, &cache);
	CHECK (lightcolor[0] == 229 && lightcolor[1] == 223 && lightcolor[2] == 193);
	d_lightstylevalue[1] = -110;
	R_LightPointColor (p, &cache);
	CHECK (lightcolor[0] == -28 && lightcolor[1] == 13 && lightcolor[2] == 9);
}

/* BSPX lightmap geometry (#1304 L4).  The floor's 16x16 square, lit three
 * ways that must agree: an LMSHIFT 3 face (a luxel every 8 texture units,
 * 3x3 of them), and a DECOUPLED_LM face whose axes say the same thing; and a
 * DECOUPLED_LM face describing the vanilla 2x2 lightmap, which must find the
 * luxels the vanilla face does. */
static byte samples3[3 * 3 * 3];
static msurflm_t lm_shift3, lm_dec3, lm_dec16;

static void BSPXFace (int which)
{
	InitWorld ();
	cl.worldmodel = &world;
	world.lightdata = samples3;
	faces[0].samples = samples3;
	faces[1].samples = NULL;	/* the step is not under these probes */
	nodes[0].children[0] = &air;
	world.numsurfaces = world.nummodelsurfaces = 1;
	if (which == 3)
	{	/* LMSHIFT 3: texturemins and extents at an 8-unit grid */
		lm_shift3.shift = 3;
		lm_shift3.size[0] = lm_shift3.size[1] = 3;
		faces[0].lm = &lm_shift3;
	}
	else if (which == -3)
	{	/* u = (x - 16 - -16) / 8, v = (y + 16 - 16) / 8 */
		memset (&lm_dec3, 0, sizeof(lm_dec3));
		lm_dec3.decoupled = true;
		lm_dec3.size[0] = lm_dec3.size[1] = 3;
		lm_dec3.vecs[0][0] = lm_dec3.vecs[1][1] = 0.125f;
		lm_dec3.unitsper[0] = lm_dec3.unitsper[1] = 8;
		faces[0].lm = &lm_dec3;
	}
	else if (which == -16)
	{
		memset (&lm_dec16, 0, sizeof(lm_dec16));
		lm_dec16.decoupled = true;
		lm_dec16.size[0] = lm_dec16.size[1] = 2;
		lm_dec16.vecs[0][0] = lm_dec16.vecs[1][1] = 0.0625f;
		lm_dec16.unitsper[0] = lm_dec16.unitsper[1] = 16;
		faces[0].lm = &lm_dec16;
	}
}

static float LightAt (float x, float y)
{
	const vec3_t p = {x, y, 8};
	R_LightPointColor ((float *)p, NULL);
	return lightcolor[0];
}

static void BSPXGeometry (void)
{
	const vec3_t start = {4,7,8}, end = {4,7,-8};
	const vec3_t edge = {16,16,8}, edge_end = {16,16,-8};
	int i, vds, vdt;

	for (i = 0; i < 27; i++)
		samples3[i] = (byte)(10 * (i / 3) + 1);	/* luxel n reads 10n + 1 */
	d_lightstylevalue[0] = 256;

	/* the probe: vanilla, then the same lightmap described by DECOUPLED_LM */
	BSPXFace (0);
	nodes[0].children[1] = &solid;
	CHECK (Trace (start, end));
	vds = ds; vdt = dt;
	CHECK (vds == 4 && vdt == 7);
	BSPXFace (-16);
	nodes[0].children[1] = &solid;
	CHECK (Trace (start, end) && ds == vds && dt == vdt);
	CHECK (Trace (edge, edge_end) && ds == 16 && dt == 16);	/* the last luxel is on it */
	lm_dec16.size[0] = 1;	/* now x = 16 is a luxel past the lightmap */
	CHECK (!Trace (edge, edge_end));
	lm_dec16.size[0] = 2;
	lm_dec16.vecs[0][3] = NAN;
	CHECK (!Trace (start, end));

	/* LMSHIFT 3: the same texture offset is twice as many sixteenths of a luxel */
	BSPXFace (3);
	nodes[0].children[1] = &solid;
	CHECK (Trace (start, end) && ds == 2 * vds && dt == 2 * vdt);
	BSPXFace (-3);
	nodes[0].children[1] = &solid;
	CHECK (Trace (start, end) && ds == 2 * vds && dt == 2 * vdt);

	/* the light under a point, read with the face's own luxel rows: luxel
	 * (s, t) is x = 8s, y = 8t on both the LMSHIFT and DECOUPLED_LM faces */
	for (i = 3; i >= -3; i -= 6)
	{
		BSPXFace (i);
		CHECK (LightAt (0, 0) == 1);		/* luxel 0 */
		CHECK (LightAt (8, 0) == 11);		/* luxel 1 */
		CHECK (LightAt (16, 0) == 21);		/* luxel 2, the row's last */
		CHECK (LightAt (0, 8) == 31);		/* luxel 3: rows are 3 wide */
		CHECK (LightAt (16, 16) == 81);		/* luxel 8, nothing read past it */
		CHECK (LightAt (4, 0) == 6);		/* halfway between 1 and 11 */
		CHECK (LightAt (0, 12) == 46);		/* halfway down, 31 and 61 */
		CHECK (LightAt (17, 0) == 0);		/* off the face */
	}
}

int main (void)
{
	LimitsAndCoordinates ();
	AngledAndBackFacing ();
	OrderedCrossings ();
	Occlusion ();
	IndirectColour ();
	StyledColour ();
	BSPXGeometry ();
	return failures != 0;
}
