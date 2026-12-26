/* Exercise software world submission and entity discovery in the same BSP walk. */
#include <assert.h>
#include "quakedef.h"
#include "r_local.h"

client_state_t cl;
cvar_t r_drawworld, r_oldskyleaf, r_farclip;
entity_t r_worldentity;
vec3_t r_origin;
mvertex_t *r_pcurrentvertbase;
clipplane_t view_clipplanes[4];
int *pfrustum_indexes[4];
int r_framecount, r_visframecount = 1, r_currentkey;

static mleaf_t leaves[2];
static efrag_t fragments[2];
static entity_t objects[2];
entity_t *cl_visedicts[MAX_VISEDICTS];
int cl_numvisedicts;
static msurface_t faces[2], *submitted;

void Sys_Error (const char *fmt, ...)
{
	(void)fmt;
	abort ();
}

void R_RenderFace (msurface_t *face, int clipflags)
{
	assert (!submitted && !clipflags);
	submitted = face;
}

static void Walk (msurface_t *expected)
{
	r_framecount++;
	r_currentkey = 0;
	cl_numvisedicts = 0;
	submitted = NULL;
	R_RenderWorld ();
	assert (submitted == expected);
}

static void Frame (int side, int clients, msurface_t *expected)
{
	cl.maxclients = clients;
	r_origin[0] = side ? -10 : 10;
	Walk (expected);
	assert (cl_visedicts[0] == &objects[side]);
	assert (leaves[side].key == 0);
	if (leaves[!side].visframe == r_visframecount)
	{
		assert (cl_numvisedicts == 2 && cl_visedicts[1] == &objects[!side]);
		assert (leaves[!side].key == 2);
	}
	else
		assert (cl_numvisedicts == 1);
}

int main (void)
{
	int i, indexes[] = {3, 4, 5, 0, 1, 2};
	mplane_t split = {.type = PLANE_X, .normal = {1, 0, 0}};
	mnode_t root = {.plane = &split, .visframe = 1, .numsurfaces = 2};
	qmodel_t world = {.nodes = &root, .surfaces = faces};
	msurface_t *marks[] = {&faces[0], &faces[1]};

	cl.worldmodel = r_worldentity.model = &world;
	faces[1].flags = SURF_PLANEBACK;
	for (i = 0; i < 2; i++)
	{
		root.children[i] = (mnode_t *)&leaves[i];
		leaves[i].contents = CONTENTS_EMPTY;
		leaves[i].visframe = r_visframecount;
		leaves[i].efrags = &fragments[i];
		fragments[i].entity = &objects[i];
		objects[i].model = &world;
		leaves[i].firstmarksurface = marks;
		leaves[i].nummarksurfaces = 2;
	}
	for (i = 0; i < 4; i++)
	{
		pfrustum_indexes[i] = indexes;
		view_clipplanes[i].normal[0] = 1;
		view_clipplanes[i].dist = -20;
	}

	r_farclip.value = 4096;
	r_drawworld.integer = 1;
	Frame (0, 1, &faces[0]);
	r_drawworld.integer = 0;
	Frame (0, 1, NULL);
	Frame (1, 1, NULL);
	Frame (1, 2, &faces[1]);
	Frame (1, 1, NULL);
	leaves[1].visframe = 0;
	Frame (0, 1, NULL);
	r_drawworld.integer = 1;
	Frame (0, 1, &faces[0]);

	/* Only the sky leaf marks face 0; both leaves reference face 1. */
	leaves[0].contents = CONTENTS_SKY;
	leaves[1].visframe = r_visframecount;
	leaves[1].firstmarksurface = &marks[1];
	leaves[1].nummarksurfaces = 1;
	Frame (0, 1, NULL);
	r_oldskyleaf.integer = 1;
	Frame (0, 1, &faces[0]);
	r_drawworld.integer = 0;
	Frame (0, 1, NULL);
	r_drawworld.integer = 1;
	r_oldskyleaf.integer = 0;
	Frame (0, 1, NULL);
	Frame (1, 1, &faces[1]);

	/* A wide front leaf starts 3 units ahead and 4 below the eye.
	 * The back leaf is in range but cannot mark the front face. */
	leaves[0].contents = CONTENTS_EMPTY;
	root.minmaxs[0] = leaves[1].minmaxs[0] = -10;
	root.minmaxs[3] = leaves[0].minmaxs[3] = 4096;
	root.minmaxs[5] = leaves[1].minmaxs[5] = 4;
	leaves[0].minmaxs[0] = 5;
	r_origin[0] = 2;
	r_origin[2] = 4;
	r_farclip.value = 5;
	Walk (&faces[0]);
	assert (cl_numvisedicts == 2 && cl_visedicts[0] == &objects[0] && cl_visedicts[1] == &objects[1]);
	r_farclip.value = 4.99f;
	Walk (NULL);
	assert (cl_numvisedicts == 1 && cl_visedicts[0] == &objects[1]);
	r_farclip.value = 5.01f;
	Walk (&faces[0]);
	assert (cl_numvisedicts == 2 && cl_visedicts[0] == &objects[0] && cl_visedicts[1] == &objects[1]);
	leaves[0].visframe = 0;
	Walk (NULL);
	assert (cl_numvisedicts == 1 && cl_visedicts[0] == &objects[1]);
	leaves[0].visframe = r_visframecount;

	/* Move beyond the entire subtree: not even the root key advances. */
	r_origin[2] = 10;
	Walk (NULL);
	assert (!cl_numvisedicts && r_currentkey == 0);
	return 0;
}
