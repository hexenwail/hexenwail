/* Project against small BSP trees using the renderer's real display polygons. */
#include "quakedef.h"
#include "gl_decal_project.h"

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf (stderr, "%d: %s\n", __LINE__, #c); failures++; } } while (0)
#define CLOSE(a, b) (fabs ((a) - (b)) < 0.0001f)

static qmodel_t world;
static mnode_t nodes[3], air, solid;
static msurface_t faces[2];
static glpoly_t polys[2];
static decal_vertex_t verts[48];
static mplane_t ground = { .normal = {0, 0, 1} };
static const vec3_t floor_quad[] = {{-8,-8,0}, {-8,8,0}, {8,8,0}, {8,-8,0}};

static void InitWorld (int count)
{
	memset (nodes, 0, sizeof(nodes));
	air.contents = CONTENTS_EMPTY;
	solid.contents = CONTENTS_SOLID;
	world.nodes = nodes;
	world.surfaces = faces;
	world.numsurfaces = world.nummodelsurfaces = count;
}

static void Face (int i, mplane_t *plane, int flags, const vec3_t *points, int n)
{
	glpoly_t *poly = &polys[i];
	int j, k;
	nodes[i].plane = faces[i].plane = plane;
	nodes[i].children[0] = nodes[i].children[1] = &air;
	nodes[i].firstsurface = i;
	nodes[i].numsurfaces = 1;
	faces[i].flags = flags;
	faces[i].polys = poly;
	poly->numverts = n;
	VectorCopy (points[0], poly->mins);
	VectorCopy (points[0], poly->maxs);
	for (j = 0; j < n; j++)
	{
		VectorCopy (points[j], poly->verts[j]);
		for (k = 0; k < 3; k++)
		{
			if (points[j][k] < poly->mins[k]) poly->mins[k] = points[j][k];
			if (points[j][k] > poly->maxs[k]) poly->maxs[k] = points[j][k];
		}
	}
}

static int Project (float x, float y, float z)
{
	vec3_t origin = {x, y, z};
	return R_ProjectDecal (&world, origin, 2, 5, verts, 48);
}

/* World polygons are clockwise when seen from the exposed side. */
static void CheckPatch (int n, int axis, float coordinate, int facing, float area)
{
	float sum = 0;
	int i;
	CHECK (n > 0 && n <= 48 && n % 3 == 0);
	for (i = 0; i < n; i++)
	{
		CHECK (CLOSE (verts[i].xyz[axis], coordinate));
		CHECK (verts[i].s >= 0 && verts[i].s <= 1);
		CHECK (verts[i].t >= 0 && verts[i].t <= 1);
	}
	for (i = 0; i < n; i += 3)
	{
		vec3_t a, b, cross;
		VectorSubtract (verts[i+1].xyz, verts[i].xyz, a);
		VectorSubtract (verts[i+2].xyz, verts[i].xyz, b);
		CrossProduct (a, b, cross);
		CHECK (cross[axis] * facing < 0);
		sum -= cross[axis] * facing * 0.5f;
	}
	CHECK (CLOSE (sum, area));
}

static void FiniteFloor (void)
{
	static const vec3_t triangle[] = {{0,0,0}, {0,8,0}, {8,0,0}};
	int i, n;
	InitWorld (1);
	Face (0, &ground, 0, triangle, 3);
	CHECK (Project (5, 4, 1) == 0); /* inside bounds, outside winding */
	n = Project (3, 3, 1);
	CheckPatch (n, 2, 0, 1, 14); /* square minus the corner above x+y=8 */
	for (i = 0; i < n; i++)
		CHECK (verts[i].xyz[0] + verts[i].xyz[1] <= 8.0001f);
}

static void SplitFloor (void)
{
	static const vec3_t left[] = {{-8,-8,0}, {-8,8,0}, {0,8,0}, {0,-8,0}};
	static const vec3_t right[] = {{0,-8,0}, {0,8,0}, {8,8,0}, {8,-8,0}};
	mplane_t split = { .normal = {1, 0, 0} };
	int i, n;
	InitWorld (2);
	Face (0, &ground, 0, left, 4);
	Face (1, &ground, 0, right, 4);
	nodes[2].plane = &split;
	nodes[2].children[0] = &nodes[1];
	nodes[2].children[1] = &nodes[0];
	world.nodes = &nodes[2];
	n = Project (0.5f, 0, 1);
	CheckPatch (n, 2, 0, 1, 16);
	for (i = 0; i < n; i++)
	{
		CHECK (CLOSE (verts[i].xyz[0], 4 * verts[i].s - 1.5f));
		CHECK (CLOSE (verts[i].xyz[1], 4 * verts[i].t - 2));
	}
	faces[0].flags = SURF_DRAWFENCE;
	CheckPatch (Project (0.5f, 0, 1), 2, 0, 1, 10);
	CHECK (Project (-0.5f, 0, 1) == 0);
}

static void WallAndFloor (void)
{
	static const vec3_t wall[] = {{5,-8,0}, {5,8,0}, {5,8,8}, {5,-8,8}};
	static const vec3_t floor_to_wall[] = {{-8,-8,0}, {-8,8,0}, {5,8,0}, {5,-8,0}};
	mplane_t x5 = { .normal = {1, 0, 0}, .dist = 5 };
	InitWorld (2);
	Face (0, &x5, SURF_PLANEBACK, wall, 4);
	Face (1, &ground, 0, floor_to_wall, 4);
	nodes[0].children[1] = &nodes[1];
	CheckPatch (Project (4, 0, 3), 0, 5, -1, 16);
	CheckPatch (Project (3, 0, 1), 2, 0, 1, 16);
	CHECK (Project (6, 0, 3) == 0);
}

static void ReachAndBackside (void)
{
	static const vec3_t underside[] = {{-8,-8,-6}, {8,-8,-6}, {8,8,-6}, {-8,8,-6}};
	mplane_t bottom = { .normal = {0, 0, 1}, .dist = -6 };
	InitWorld (2);
	Face (0, &ground, 0, floor_quad, 4);
	CheckPatch (Project (0, 0, 5), 2, 0, 1, 16);
	CHECK (Project (0, 0, 5.01f) == 0);
	CheckPatch (Project (0, 0, -0.05f), 2, 0, 1, 16);
	CHECK (Project (0, 0, -0.11f) == 0);
	nodes[0].children[1] = &solid;
	CheckPatch (Project (0, 0, -4), 2, 0, 1, 16);
	CHECK (Project (0, 0, -4.3f) == 0);

	/* Embedded in a slab: do not paint both walls or prefer the farther one. */
	Face (1, &bottom, SURF_PLANEBACK, underside, 4);
	nodes[0].children[1] = &nodes[1];
	nodes[1].children[0] = &solid;
	CheckPatch (Project (0, 0, -4), 2, -6, -1, 16);
	CheckPatch (Project (0, 0, -2), 2, 0, 1, 16);
}

static void CapacityAndExclusions (void)
{
	static const int excluded[] = {SURF_DRAWSKY, SURF_DRAWTURB, SURF_DRAWFENCE, SURF_TRANSLUCENT};
	const vec3_t origin = {0, 0, 1};
	size_t i;
	InitWorld (2);
	Face (0, &ground, 0, floor_quad, 4);
	verts[0].s = verts[3].s = verts[4].s = verts[5].s = -1;
	CHECK (R_ProjectDecal (&world, origin, 2, 5, verts, 2) == 0);
	CHECK (verts[0].s == -1);
	CHECK (R_ProjectDecal (&world, origin, 2, 5, verts, 5) == 3);
	CHECK (verts[3].s == -1 && verts[4].s == -1 && verts[5].s == -1);

	/* Inline models share the surface array but aren't part of the world. */
	Face (1, &ground, 0, floor_quad, 4);
	nodes[0].numsurfaces = 2;
	world.nummodelsurfaces = 1;
	for (i = 0; i < sizeof(excluded)/sizeof(excluded[0]); i++)
	{
		faces[0].flags = excluded[i];
		CHECK (Project (0, 0, 1) == 0);
	}
}

int main (void)
{
	FiniteFloor ();
	SplitFloor ();
	WallAndFloor ();
	ReachAndBackside ();
	CapacityAndExclusions ();
	return failures != 0;
}
