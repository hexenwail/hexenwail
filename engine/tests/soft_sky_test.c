/* Exercise classic sky loading, composition and 8-bit span drawing (#1056). */
#include <assert.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

double realtime;
vec3_t vpn = {0, 0, 1}, vright = {1, 0, 0}, vup = {0, 1, 0};
float xcenter = 1, ycenter = 1, xscale = 100, yscale = 100;
int screenwidth = 4;
static byte pixels[3][4], palette[256][3];
pixel_t *d_viewbuffer = &pixels[0][0];
byte *host_basepal = &palette[0][0];
static struct {
	texture_t texture;
	byte texels[128][256];
} sky;

/* Looking straight up, the centre and its right neighbour sample (0,0)
 * and (1,0). Only the diagonal has clouds; the other pixel sees the back. */
static void CheckPixel (double time, float back, float front, int b, byte center)
{
	espan_t span = {.u = 1, .v = 1, .count = 2};
	realtime = time;
	r_skyspeed_back.value = back;
	r_skyspeed_front.value = front;
	R_SetSkyFrame ();
	D_DrawSkyScans8 (&span);
	assert (pixels[1][1] == center);
	assert (pixels[1][2] == sky.texels[b][128 + ((b + 1) & 127)]);
}

static void Check (double time, float back, float front, int b, int f)
{
	CheckPixel (time, back, front, b, sky.texels[f][f]);
}

static void CheckOpacity (float alpha, byte center)
{
	r_skyalpha.value = alpha;
	CheckPixel (0, 0, 0, 0, center);
}

static void CheckFlat (byte color)
{
	espan_t tail = {.u = 2, .v = 2, .count = 1};
	espan_t span = {.u = 1, .v = 1, .count = 2, .pnext = &tail};
	int x, y;

	memset (pixels, 42, sizeof(pixels));
	r_fastsky.value = 1;
	R_SetSkyFrame ();
	D_DrawSkyScans8 (&span);
	for (y = 0; y < 3; y++)
		for (x = 0; x < 4; x++)
		{
			int drawn = (y == 1 && (x == 1 || x == 2)) || (y == 2 && x == 2);
			assert (pixels[y][x] == (drawn ? color : 42));
		}
	r_fastsky.value = 0;
}

int main (void)
{
	int i;
	r_skyalpha.value = 1;
	sky.texture.width = 256;
	sky.texture.height = 128;
	sky.texture.offsets[0] = sizeof(texture_t);
	for (i = 0; i < 128; i++)
	{
		sky.texels[i][i] = 1 + i;
		sky.texels[i][128 + ((i + 1) & 127)] = 254 - i;
	}
	R_InitSky (&sky.texture);
	Check (1, 8, 16, 8, 16);
	Check (16.125, 8, 16, 1, 2);
	Check (1.5, 0, 2.5f, 0, 3);
	Check (1.5, 2.5f, 0, 3, 0);
	Check (1.5, -0.5f, -2.5f, 127, 124);
	Check (1.5, 0.5f, -0.5f, 0, 127);
	Check (4294967296.25, -8, 16, 126, 4);
	Check (1, NAN, INFINITY, 0, 0);
	Check (3, 5, 5, 15, 15);
	Check (4, 5, 5, 20, 20);
	Check (5, 0, 0, 0, 0);

	/* Reload at the same frozen phase. The first column also supplies
	 * seam padding, which must not count towards the average. */
	memset (sky.texels, 0, sizeof(sky.texels));
	sky.texels[0][0] = 7;
	sky.texels[0][128] = 9;
	sky.texels[0][129] = 55;
	sky.texels[1][1] = sky.texels[2][2] = 9;
	sky.texels[1][129] = 7;
	sky.texels[1][130] = 56;
	sky.texels[127][255] = 9;
	sky.texels[127][128] = 57;
	memset (palette, 255, sizeof(palette));
	memcpy (palette[7], (byte[]){240, 60, 0}, 3);
	memcpy (palette[9], (byte[]){0, 90, 180}, 3);
	memcpy (palette[111], (byte[]){120, 74, 90}, 3);
	memcpy (palette[255], (byte[]){120, 75, 90}, 3);
	memcpy (palette[186], (byte[]){80, 81, 120}, 3);
	memcpy (palette[187], (byte[]){160, 70, 60}, 3);
	memset (palette[5], 0, 3);
	R_InitSky (&sky.texture);
	Check (6, 0, 0, 0, 0);
	CheckFlat (186);
	Check (7, 0, 0, 0, 0);

	/* Change only opacity. At 50% the exact RGB match is the reserved
	 * transparency index; use the nearest drawable colour instead. */
	CheckOpacity (0.67f, 187);
	CheckOpacity (0.5f, 111);
	CheckOpacity (0, 9);
	CheckFlat (186);
	CheckOpacity (-1, 9);
	CheckOpacity (0.5f, 111);
	CheckOpacity (1, 7);
	CheckOpacity (2, 7);

	/* Both layers move, then the front freezes as the back wraps. */
	CheckOpacity (0.67f, 187);
	CheckPixel (1, 1, 2, 1, 186);
	CheckPixel (1, -1, 0, 127, 187);
	r_skyalpha.value = 0;
	CheckPixel (1, 1, 2, 1, 7);
	CheckPixel (1, -1, 0, 127, 9);

	/* Same indices, alpha and phases, but a new map's palette. */
	CheckOpacity (0.5f, 111);
	memcpy (palette[112], palette[111], 3);
	memset (palette[111], 255, 3);
	R_InitSky (&sky.texture);
	CheckOpacity (0.5f, 112);

	sky.texels[0][129] = 255;
	R_InitSky (&sky.texture);
	CheckOpacity (0.5f, 112); /* A hole passes through even index 255. */

	memset (sky.texels, 0, sizeof(sky.texels));
	sky.texels[0][128] = 7;
	R_InitSky (&sky.texture);
	CheckOpacity (0.5f, 7);
	CheckFlat (5); /* No opaque clouds: nearest black, not the back layer. */
	return 0;
}
