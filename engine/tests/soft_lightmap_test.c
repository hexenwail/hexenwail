/* Run the frame's lighting check and real surface cache on one lightmap block. */
#include <assert.h>
#include "../hexen2/r_misc.c"
#include "d_local.h"

client_state_t cl;
entity_t *currententity;
dlight_t cl_dlights[MAX_DLIGHTS];
cvar_t r_dlight_occlusion;
viddef_t vid;
surfcache_t *d_initial_rover;
qboolean d_roverwrapped;

void Sys_Error (const char *error, ...) { fprintf (stderr, "%s\n", error); abort (); }
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list args;
	(void)flags;
	va_start (args, fmt);
	vprintf (fmt, args);
	va_end (args);
}

static union { surfcache_t align; byte bytes[4096]; } heap;
static struct { texture_t header; byte pixels[256 + 64 + 16 + 4]; } texture = {
	.header = {.name = "stone", .width = 16, .height = 16}
};
static mtexinfo_t info = {.texture = &texture.header, .vecs = {{1,0,0,0}, {0,1,0,0}}};
static mplane_t plane = {.normal = {0,0,1}};
static byte samples[] = {0,0,128,128};
static qmodel_t world = {.lightdata = samples};
static msurface_t face = {.plane = &plane, .texinfo = &info, .extents = {16,16},
	.styles = {0,255,255,255}, .samples = samples};
static byte colormap[VID_GRADES][256];

static byte *Draw (int mip, int lightmap)
{
	r_lightmap.integer = lightmap;
	R_CheckVariables ();
	return D_CacheSurface (&face, mip)->data;
}

int main (void)
{
	int mip, i, offset = 0;
	entity_t brush = {.model = &world, .abslight = 255};
	byte *pixels;

	/* Disjoint output ranges for white and the two diffuse colours make
	 * the chosen colour and interpolated lighting grade both observable. */
	for (i = 0; i < VID_GRADES; i++)
	{
		colormap[i][31] = 31 + i;
		colormap[i][41] = 96 + i;
		colormap[i][42] = 160 + i;
		colormap[i][255] = 255;
	}
	vid.colormap = colormap[0];
	cl.worldmodel = r_worldentity.model = &world;
	currententity = &r_worldentity;
	d_lightstylevalue[0] = 256;
	r_dynamic.integer = 0;
	D_InitCaches (heap.bytes, sizeof(heap.bytes));

	for (mip = 0; mip < 4; mip++)
	{
		int size = 16 >> mip;
		byte *source = texture.pixels + offset;
		texture.header.offsets[mip] = sizeof(texture_t) + offset;
		offset += size * size;
		for (i = 0; i < size * size; i++)
			source[i] = 41 + (i & 1);

		/* No dlight stamp or style change to force a redraw either way. */
		pixels = Draw (mip, 0);
		assert (pixels[0] == 96 + 63 && pixels[1] == 160 + 63);
		pixels = Draw (mip, 1);
		for (i = 0; i < size * size; i++)
			assert (pixels[i] == 31 + 63 - (i / size) * (32 / size));
		pixels = Draw (mip, 0);
		for (i = 0; i < size * size; i++)
			assert (pixels[i] == (i & 1 ? 160 : 96) + 63 - (i / size) * (32 / size));
	}

	currententity = &brush;
	texture.pixels[0] = 0;
	texture.pixels[1] = TRANSPARENT_COLOR;
	pixels = Draw (0, 1);
	assert (pixels[0] == 31 + 63 && pixels[1] == TRANSPARENT_COLOR);
	texture.header.name[0] = '{';
	r_fullbright.integer = 1;
	pixels = Draw (0, 1);
	assert (pixels[0] == 0 && pixels[1] == TRANSPARENT_COLOR);
	assert (pixels[2] == 31 && pixels[3] == 31);
	pixels = Draw (0, 0);
	assert (pixels[2] == 96 && pixels[3] == 160);
	r_fullbright.integer = 0;
	assert (Draw (0, 1)[2] == 31 + 63);

	/* An absolute-light instance shares the cache and abslight value,
	 * but does not use the baked map. Neither does a face without samples. */
	brush.drawflags = MLS_ABSLIGHT;
	assert (Draw (0, 1)[2] == 96);
	brush.drawflags = 0;
	assert (Draw (0, 1)[2] == 31 + 63);
	face.samples = NULL;
	assert (Draw (0, 0)[2] == 96 + 63);
	assert (Draw (0, 1)[2] == 96 + 63);

	/* Style and dynamic contributions must reach the same white surface. */
	face.samples = samples;
	d_lightstylevalue[0] = 128;
	assert (Draw (0, 1)[8 * 16] == 31 + 55);
	r_dynamic.integer = 1;
	face.dlightframe = r_framecount;
	face.dlightbits[0] = 1;
	cl_dlights[0].radius = 32;
	assert (Draw (0, 1)[15] == 31 + 59);
	r_dynamic.integer = 0;
	r_framecount++;
	assert (Draw (0, 1)[15] == 31 + 63);
	return 0;
}
