/* Exercise inline brush hulls with the renderer's node and leaf layouts. */
#include "quakedef.h"
#include "gl_fogvolume.h"

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf (stderr, "%d: %s\n", __LINE__, #c); failures++; } } while (0)

static mleaf_t air = { .contents = CONTENTS_EMPTY };
static mleaf_t solid = { .contents = CONTENTS_SOLID };
static mplane_t planes[] = {
	{ .normal = {0,0,1}, .type = PLANE_Z }, /* world */
	{ .normal = {0,0,1}, .type = PLANE_Z, .dist = 4 },
	{ .normal = {0,0,1}, .type = PLANE_Z, .dist = -4 },
	{ .normal = {0,1,0}, .type = PLANE_Y, .dist = 8 },
	{ .normal = {0,1,0}, .type = PLANE_Y, .dist = -8 },
	{ .normal = {1,0,0}, .type = PLANE_X, .dist = 8 },
	{ .normal = {1,0,0}, .type = PLANE_X, .dist = -8 },
	{ .normal = {1,0,0}, .type = PLANE_X, .dist = -4 },
	{ .normal = {1,0,0}, .type = PLANE_X, .dist = 4 },
	{ .normal = {0.6f,0.8f,0}, .type = PLANE_ANYY, .dist = 6 }
};

/* Within the box, x <= -4 is one island.  x > 4 is another, with a
 * diagonal cut.  The world itself contains neither. */
static mnode_t nodes[] = {
	{ .plane = &planes[0], .children = {(mnode_t *)&air, (mnode_t *)&air} },
	{ .plane = &planes[1], .children = {(mnode_t *)&air, &nodes[2]} },
	{ .plane = &planes[2], .children = {&nodes[3], (mnode_t *)&air} },
	{ .plane = &planes[3], .children = {(mnode_t *)&air, &nodes[4]} },
	{ .plane = &planes[4], .children = {&nodes[5], (mnode_t *)&air} },
	{ .plane = &planes[5], .children = {(mnode_t *)&air, &nodes[6]} },
	{ .plane = &planes[6], .children = {&nodes[7], (mnode_t *)&air} },
	{ .plane = &planes[7], .children = {&nodes[8], (mnode_t *)&solid} },
	{ .plane = &planes[8], .children = {&nodes[9], (mnode_t *)&air} },
	{ .plane = &planes[9], .children = {(mnode_t *)&air, (mnode_t *)&solid} }
};
static dmodel_t models[2] = {
	[1] = { .mins = {-9,-9,-5}, .maxs = {9,9,5}, .headnode = {1} }
};
static qmodel_t world = {
	.nodes = nodes, .numnodes = sizeof(nodes) / sizeof(nodes[0]),
	.submodels = models, .numsubmodels = 2
};

int main (void)
{
	const vec3_t zero = {0,0,0}, left = {-6,0,0}, right = {6,0,0};
	const vec3_t offset = {40,-30,20}, moved = {46,-30,20};

	CHECK (FogVolume_Contains (&world, 1, zero, left));
	CHECK (FogVolume_Contains (&world, 1, zero, right));
	CHECK (!FogVolume_Contains (&world, 1, zero, zero));
	CHECK (!FogVolume_Contains (&world, 1, zero, (vec3_t){6,5,0}));
	CHECK (!FogVolume_Contains (&world, 1, zero, (vec3_t){6,0,4.5f}));
	CHECK (!FogVolume_Contains (&world, 1, zero, (vec3_t){6,0,-6}));
	CHECK (FogVolume_Contains (&world, 1, offset, moved));
	CHECK (!FogVolume_Contains (&world, 1, offset, right));
	CHECK (!FogVolume_Contains (&world, 1, offset, (vec3_t){46,-25,20}));

	/* Exactly on a split, take the back child as Mod_PointInLeaf does. */
	CHECK (FogVolume_Contains (&world, 1, zero, (vec3_t){-4,0,0}));
	CHECK (!FogVolume_Contains (&world, 1, zero, (vec3_t){4,0,0}));

	CHECK (!FogVolume_Contains (&world, -1, zero, left));
	CHECK (!FogVolume_Contains (&world, 0, zero, left));
	CHECK (!FogVolume_Contains (&world, 2, zero, left));
	models[1].headnode[0] = -1;
	CHECK (!FogVolume_Contains (&world, 1, zero, left));
	models[1].headnode[0] = world.numnodes;
	CHECK (!FogVolume_Contains (&world, 1, zero, left));
	models[1].headnode[0] = 1;
	nodes[1].children[1] = &nodes[1];
	CHECK (!FogVolume_Contains (&world, 1, zero, left));
	return failures != 0;
}
