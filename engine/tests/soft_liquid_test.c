/* Exercise the real opaque, quick-translucent and depth-tested liquid spans (#12). */
#include <assert.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

client_state_t cl;
cvar_t r_transwater;
int screenwidth;
byte *mainTransTable;

enum { WIDTH = 131, BACKGROUND = 7, OCCLUDER = 17 };
static byte texture[64 * 64], blend[256 * 256], pixels[WIDTH];
static short depth[WIDTH];

/* Sample in texel space. The classic table uses 3.14159, not pi, and
 * continues past entry 127 rather than repeating its first half. */
static int Sample (double coord, int other, int phase, int amplitude)
{
	double angle = (phase + (other & 127)) * 3.14159 / 64;
	return (int)(coord + amplitude * (1 + sin(angle))) & 63;
}

static void Check (double time, float amount, float speed, int amplitude, int phase)
{
	espan_t span = {.count = WIDTH};
	surf_t surface = {.spans = &span};
	int mode, x;

	cl.time = time;
	gl_waterwarp_amount.value = amount;
	gl_waterwarp_speed.value = speed;
	for (mode = 0; mode < 3; mode++)
	{
		surface.flags = mode ? SURF_TRANSLUCENT : 0;
		memset (pixels, BACKGROUND, sizeof(pixels));
		memset (depth, 0, sizeof(depth));
		if (mode == 2)
			depth[OCCLUDER] = 24576;
		Turbulent8 (&surface);

		for (x = 0; x < WIDTH; x++)
		{
			int s = Sample (125.5 + x, 127, phase, amplitude);
			int t = Sample (127, 125 + x, phase, amplitude);
			byte expected = texture[64 * t + s];
			if (mode)
				expected = mode == 2 && x == OCCLUDER ? BACKGROUND : 255 - expected;
			assert (pixels[x] == expected);
		}
	}
}

int main (void)
{
	int i;
	for (i = 0; i < 64 * 64; i++)
		texture[i] = (i % 64) + 67 * (i / 64);
	for (i = 0; i < 256; i++)
		blend[256 * i + BACKGROUND] = 255 - i;
	cacheblock = texture;
	mainTransTable = blend;
	d_viewbuffer = pixels;
	d_pzbuffer = depth;
	screenwidth = d_zwidth = WIDTH;
	r_transwater.integer = 1;

	/* Constant depth, one texel per pixel, crossing both the texture seam
	 * and the phase wrap in a span with a short final subdivision. */
	d_ziorigin = d_sdivzstepu = 0.5f;
	d_sdivzorigin = 125.5f * d_ziorigin;
	d_tdivzorigin = 127 * d_ziorigin;
	bbextents = bbextentt = 512 << 16;

	Check (6.375, 0.5f, 0.5f, 8, 127); /* original software pixels */
	Check (6.375, 0, 0.5f, 0, 0);      /* no residual texture shift */
	Check (1.125, -1, 1, 0, 0);
	Check (1.125, 0.5f, 0, 8, 0);      /* frozen, not flat */
	Check (6.375, 0.5f, 0, 8, 0);
	Check (1.125, 0.5f, -1, 8, 0);
	Check (2.25, 0.25f, 0.25f, 4, 22);
	Check (1.125, 1, 1, 16, 45);
	Check (1.125, 4, 4, 64, 52);
	Check (1.125, 10, 10, 64, 52);
	Check (6.375, 0.5f, 0.5f, 8, 127); /* restore after live changes */
	return 0;
}
