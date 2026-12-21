/* Exercise the real opaque, quick-translucent and depth-tested liquid spans (#12). */
#include <assert.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

client_state_t cl;
int screenwidth;
byte *mainTransTable;

enum { WIDTH = 131, BACKGROUND = 7, OCCLUDER = 17 };
static byte texture[64 * 64], blend[256 * 256], pixels[4 * WIDTH];
static short depth[4 * WIDTH];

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
		surface.flags = SURF_DRAWTURB | (mode ? SURF_TRANSLUCENT : 0);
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
			assert (depth[x] == (mode == 2 && x == OCCLUDER ? 24576 : mode ? 16384 : 0));
		}
	}
}

/* A clipped run crossing two 16-pixel subdivisions and a short tail.
 * The same screen positions must survive with and without a Z blocker. */
static void CheckOpacity (float alpha, int tinted, int solid)
{
	espan_t span = {.u = 3, .count = 37};
	surf_t surface = {.flags = SURF_DRAWTURB | SURF_TRANSLUCENT, .spans = &span,
		.coverage = R_WaterCoverage (alpha)};
	int n, x, y;

	for (n = 0; n < 3; n++)
	{
		for (y = 0; y < 4; y++)
		{
			span.v = y;
			memset (pixels, BACKGROUND, sizeof(pixels));
			memset (depth, 0, sizeof(depth));
			for (x = 0; x < WIDTH; x++)
				if (n == 2 || (n == 1 && x % 7 == 3))
					depth[y * WIDTH + x] = 24576;
			Turbulent8 (&surface);
			for (x = 0; x < WIDTH; x++)
			{
				int i = y * WIDTH + x;
				int blocked = n == 2 || (n == 1 && x % 7 == 3);
				int covered = !blocked && x >= span.u && x < span.u + span.count &&
					Stipple_Passes (x, y, tinted + solid);
				int s = Sample (125.5 + x, 127, 127, 8);
				int t = Sample (127, 125 + x, 127, 8);
				int color = texture[64 * t + s];
				if (!Stipple_Passes (x, y, solid))
					color = 255 - color;
				assert (pixels[i] == (covered ? color : BACKGROUND));
				assert (depth[i] == (blocked ? 24576 : covered ? 16384 : 0));
			}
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

	/* Opaque spans with decreasing S and increasing T, including
	 * single-pixel tails and a final full eight-pixel subdivision. */
	cachewidth = 64;
	bbextents = bbextentt = (64 << 16) - 1;
	d_ziorigin = 0.5f;
	d_sdivzorigin = 30.0f;
	d_sdivzstepu = -0.5f;
	d_tdivzorigin = 1.0f;
	d_tdivzstepu = 0.25f;
	for (int n = 1; n <= 48; n++)
	{
		espan_t span = {.u = 3, .count = n};
		memset (pixels, BACKGROUND, sizeof(pixels));
		D_DrawSpans8 (&span);
		assert (pixels[2] == BACKGROUND && pixels[3+n] == BACKGROUND);
		for (i = 3; i < 3+n; i++)
			assert (pixels[i] == texture[(2 + i/2) * 64 + 60 - i]);
	}
	d_tdivzstepu = 0;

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

	CheckOpacity (0.1f, 5, 0);
	CheckOpacity (0.165f, 8, 0);
	CheckOpacity (0.32f, 16, 0);
	CheckOpacity (0.33f, 16, 0);
	CheckOpacity (0.34f, 16, 0);
	CheckOpacity (0.5f, 12, 4);
	CheckOpacity (0.665f, 8, 8);
	CheckOpacity (0.9f, 2, 14);

	/* The four samples fit; the unused fifth step reaches 1.0. */
	{
		espan_t span = {.count = 4};
		surf_t surface = {.flags = SURF_DRAWTURB | SURF_TRANSLUCENT, .spans = &span};
		d_ziorigin = 0.5f;
		d_zistepu = 0.125f;
		d_sdivzorigin = d_tdivzorigin = d_sdivzstepu = 0;
		memset (depth, 0, sizeof(depth));
		Turbulent8 (&surface);
		for (i = 0; i < 4; i++)
			assert (depth[i] == 16384 + 4096 * i);
		memset (depth, 0, sizeof(depth));
		D_DrawZSpans (&span);
		for (i = 0; i < 4; i++)
			assert (depth[i] == 16384 + 4096 * i);

		/* A stipple hole must not interrupt the depth ramp. */
		surface.coverage = -8;
		memset (depth, 0, sizeof(depth));
		Turbulent8 (&surface);
		assert (depth[0] == 16384 && depth[1] == 0);
		assert (depth[2] == 24576 && depth[3] == 0);
	}
	/* A decreasing depth ramp with both alignments and odd/even tails.
	 * Neither the leading pixel nor the final pair may escape the span. */
	d_ziorigin = 0.75f;
	d_zistepu = -1.0f / 256;
	for (int start = 1; start <= 2; start++)
	{
		for (int n = 1; n <= 128; n++)
		{
			espan_t span = {.u = start, .count = n};
			memset (depth, 0, sizeof(depth));
			D_DrawZSpans (&span);
			assert (!depth[start - 1] && !depth[start + n]);
			for (i = start; i < start + n; i++)
				assert (depth[i] == 24576 - 128 * i);
		}
	}
	return 0;
}
