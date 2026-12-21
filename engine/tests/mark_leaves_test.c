/* A view leaf's PVS must replace the all-visible marks even without moving. */
#include <assert.h>
#ifdef GLQUAKE
#include "gl_rmain.c"
#include "gl_worldcull.c"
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

#ifdef GLQUAKE
static void CheckCullMask (void)
{
	mleaf_t cells[33] = {0};
	mnode_t node = {.minmaxs = {-10, -10, -10, 100, 10, 10}};
	qmodel_t world = {.nodes = &node, .leafs = cells, .numleafs = 32};
	unsigned int bits[2];
	byte pvs[] = {1, 0, 2, 0xc0};

	cl.worldmodel = &world;
	r_oldviewleaf = NULL;
	r_viewleaf = &cells[1];
	cells[1].compressed_vis = pvs;
	cells[31].contents = CONTENTS_SKY;
	cells[32].minmaxs[0] = 3;
	cells[32].minmaxs[1] = 4;
	cells[32].minmaxs[3] = 100;
	cells[32].minmaxs[4] = 10;
	r_farclip.value = 8192;
	vis_bits = bits;
	vis_bytes = sizeof(bits);
	R_MarkLeaves ();
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && bits[1] == 1);
	wc_last_leaf = r_oldviewleaf = r_viewleaf;
	r_oldskyleaf.integer = 1;
	WC_MarkLeaves (&world);
	assert (bits[0] == 0x80000002u && bits[1] == 1);
	r_novis.integer = 1;
	R_MarkLeaves ();
	WC_MarkLeaves (&world);
	assert (bits[0] == 0xfffffffeu && bits[1] == 1);
	r_oldskyleaf.integer = 0;
	WC_MarkLeaves (&world);
	assert (bits[0] == 0x7ffffffeu && bits[1] == 1);
	r_novis.integer = 0;
	R_MarkLeaves ();
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && bits[1] == 1);

	/* Same PVS throughout. Leaf 32 starts exactly five units away,
	 * though its centre is much farther. Move, then change range. */
	r_farclip.value = 5;
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && bits[1] == 1);
	r_origin[0] = -1;
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && !bits[1]);
	r_farclip.value = 6;
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && bits[1] == 1);
	r_farclip.value = 4;
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && !bits[1]);
	r_farclip.value = 8192;
	WC_MarkLeaves (&world);
	assert (bits[0] == 2 && bits[1] == 1);
}

#ifndef USE_GLES
static void CheckBrushOrder (void)
{
	/* A single surface, a gap (no surfaces in this pass), a mixed
	 * instance and a final already-sorted one. Shared textures still
	 * need index order, and a low texture must not cross instances. */
	world_surf_key_t keys[] = {
		{.instance = 0, .tex = 9, .first = 3},
		{.instance = 2, .tex = 7, .first = 6},
		{.instance = 2, .tex = 2, .first = 12},
		{.instance = 2, .tex = 7, .first = 18},
		{.instance = 2, .tex = 2, .first = 24},
		{.instance = 3, .tex = 1, .first = 30},
		{.instance = 3, .tex = 1, .first = 36}
	};
	const GLuint order[] = {3, 12, 24, 6, 18, 30, 36};
	int i;

	R_SortBrushKeys (keys, 7);
	for (i = 0; i < 7; i++)
		assert (keys[i].first == order[i]);

	/* A late inversion in a long sorted prefix, then a larger brush
	 * with one shared texture. Move the counts with their index ranges. */
	{
		world_surf_key_t batch[96];
		for (i = 0; i < 96; i++)
		{
			GLuint index = i < 24 ? (i + 1) % 24 : 95 - i;
			batch[i] = (world_surf_key_t){.instance = i < 24 ? 1 : 2,
				.tex = i < 24 ? 9 : 4, .first = 3 * index, .count = 3 * (index + 1)};
		}
		R_SortBrushKeys (batch, 96);
		for (i = 0; i < 96; i++)
		{
			GLuint index = i < 24 ? i : i - 24;
			assert (batch[i].instance == (i < 24 ? 1 : 2));
			assert (batch[i].first == 3 * index && batch[i].count == 3 * (index + 1));
		}
	}
}
#endif
#endif

int main (void)
{
	byte first[] = {0x81, 0xff}, second[] = {0x02, 0, 1};
	qmodel_t world = {.leafs = leaves, .numleafs = 9};
	efrag_t fragment = {0};
	int i, stamp;

	cl.worldmodel = &world;
	/* A recycled pool slot must no longer be reachable from the last
	 * world leaf. The next leaf belongs to a different model. */
	for (i = 1; i <= 10; i++)
		leaves[i].efrags = &fragment;
	world.numleafs = 1;
	R_InitEfrags ();
	assert (!leaves[1].efrags && leaves[2].efrags == &fragment);
	world.numleafs = 9;
	R_InitEfrags ();
	for (i = 1; i <= world.numleafs; i++)
		assert (!leaves[i].efrags);
	assert (leaves[10].efrags == &fragment);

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
	/* So does the planar water reflection's pass (#30). */
	r_waterpass = true;
	Frame (1, 0, SECOND);
	r_waterpass = false;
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
#ifdef GLQUAKE
	CheckCullMask ();
#ifndef USE_GLES
	CheckBrushOrder ();
#endif
#endif
	return 0;
}
