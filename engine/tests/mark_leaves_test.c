/* A view leaf's PVS must replace the all-visible marks even without moving. */
#include <assert.h>
#ifdef GLQUAKE
#include "gl_rmain.c"
#else
#include "r_main.c"
#endif

client_state_t cl;

/* Masks here are indexed by leaf number, not PVS bit. Leaf 0 is solid;
 * leaf 10 guards the padding bits beyond the last visible leaf. */
enum { FIRST = (1 << 1) | (1 << 8) | (1 << 9), SECOND = 1 << 2, ALL = 0x3fe };
static mleaf_t leaves[11];
static mnode_t root, left, right;

static void Frame (int eye, int novis, int expected)
{
	int i;

	/* As in R_SetupFrame, including while the camera is stationary. */
	r_oldviewleaf = r_viewleaf;
	r_viewleaf = &leaves[eye];
	r_novis.integer = novis;
	R_MarkLeaves ();

	for (i = 0; i < 11; i++)
		assert ((leaves[i].visframe == r_visframecount) == !!(expected & (1 << i)));
	assert (root.visframe == r_visframecount);
	assert ((left.visframe == r_visframecount) == !!(expected & FIRST));
	assert ((right.visframe == r_visframecount) == !!(expected & SECOND));
}

int main (void)
{
	byte first[] = {0x81, 0xff}, second[] = {0x02, 0, 1};
	qmodel_t world = {.leafs = leaves, .numleafs = 9};
	int i, stamp;

	cl.worldmodel = &world;
	left.parent = right.parent = &root;
	for (i = 1; i <= world.numleafs; i++)
		leaves[i].parent = i == 2 ? &right : &left;
	leaves[1].compressed_vis = first;
	leaves[2].compressed_vis = second;

	Frame (1, 0, FIRST);
	Frame (1, 1, ALL);
	Frame (1, 0, FIRST);
	stamp = r_visframecount;
	Frame (1, 0, FIRST);
	assert (r_visframecount == stamp);
	Frame (2, 0, SECOND);
#ifdef GLQUAKE
	mirror = true;
	Frame (1, 0, SECOND);
	mirror = false;
	r_viewleaf = &leaves[2];
#endif
	Frame (2, 1, ALL);
	stamp = r_visframecount;
	Frame (1, 1, ALL);
	assert (r_visframecount == stamp);

	/* R_NewMap clears the view, even if the map reuses leaf storage. */
	r_viewleaf = NULL;
	leaves[2].visframe = 0;
	Frame (1, 1, ALL);
	Frame (1, 0, FIRST);
	return 0;
}
