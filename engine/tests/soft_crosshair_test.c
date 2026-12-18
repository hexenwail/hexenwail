/* Exercise the software crosshair against a padded framebuffer (#889). */
#include <assert.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include "draw.c"

viddef_t vid;
vrect_t scr_vrect;
cvar_t crosshair, crosshaircolor, cl_crossx, cl_crossy, scr_crosshairscale;
int draw_canvas_x, draw_canvas_y, r_pixbytes, trans_level;
unsigned short d_8to16table[256];
byte *mainTransTable;

enum { WIDTH = 37, HEIGHT = 35, STRIDE = 40, GUARD = 32, COLOR = 42 };
static byte charset[256*128];
static const byte glyph[8][8] = {
	{1, 0, 0, 2, 0, 0, 0, 3},
	{0, 0, 0, 4},
	{0, 0, 0, 5},
	{6, 7, 8, 9, 10, 11, 12, 13},
	{0, 0, 0, 14},
	{0, 0, 0, 15},
	{0, 0, 0, 16},
	{17, 0, 0, 18, 0, 0, 0, 19}
};
static unsigned short pixels[(HEIGHT + 2*GUARD) * STRIDE];
static unsigned short expected[(HEIGHT + 2*GUARD) * STRIDE];

static void Check (float offset_x, float offset_y, int cx, int cy, int scale)
{
	int x, y;

	memset (pixels, 0xa5, sizeof(pixels));
	memset (expected, 0xa5, sizeof(expected));
	cl_crossx.value = offset_x;
	cl_crossy.value = offset_y;
	Draw_Crosshair ();

	/* Only the visible intersection may change, never padding or guards. */
	for (y = 0; y < HEIGHT; y++)
	{
		for (x = 0; x < WIDTH; x++)
		{
			int dx = x - cx, dy = y - cy;
			int i = (y + GUARD)*STRIDE + x;
			byte ink = 0;
			if (crosshair.integer == 2)
			{
				/* Index the 7x7 dot grid from its top-left edge. */
				int left = -(7*scale/2);
				int u, v;
				if (dx < left || dy < left)
					continue;
				u = abs((dx - left)/scale - 3);
				v = abs((dy - left)/scale - 3);
				if ((!u || !v) && (u + v == 1 || u + v == 3))
					ink = COLOR;
			}
			else if (dx >= -4*scale && dx < 4*scale && dy >= -4*scale && dy < 4*scale)
				ink = glyph[(dy + 4*scale)/scale][(dx + 4*scale)/scale];
			if (!ink)
				continue;
			if (r_pixbytes == 1)
				((byte *)expected)[i] = ink;
			else
				expected[i] = d_8to16table[ink];
		}
	}
	assert (!memcmp (pixels, expected, sizeof(pixels)));
}

int main (void)
{
	int x, y, scale;

	vid.width = vid.conwidth = WIDTH;
	vid.height = vid.conheight = HEIGHT;
	scr_vrect.x = 1;
	scr_vrect.y = 2;
	scr_vrect.width = 13;
	scr_vrect.height = 9;
	crosshaircolor.integer = COLOR;
	draw_chars = charset;
	for (y = 0; y < 8; y++)
		memcpy (charset + (8+y)*256 + 11*8, glyph[y], 8); /* '+' */
	for (x = 0; x < 256; x++)
		d_8to16table[x] = 0x1200 + x;
	for (r_pixbytes = 1; r_pixbytes <= 2; r_pixbytes++)
	{
		vid.conrowbytes = STRIDE * r_pixbytes;
		vid.conbuffer = (byte *)pixels + GUARD * vid.conrowbytes;
		for (crosshair.integer = 1; crosshair.integer <= 2; crosshair.integer++)
		{
			draw_canvas_x = draw_canvas_y = 0;
			scr_crosshairscale.integer = INT_MIN;
			Check (0, 0, 7, 6, 1);
			scr_crosshairscale.integer = INT_MAX;
			Check (10, 10, 17, 16, 4);
			draw_canvas_x = 2;
			draw_canvas_y = 1;
			for (scale = 0; scale <= 4; scale++)
			{
				int s = scale ? scale : 1;
				scr_crosshairscale.integer = scale;
				Check (9.75f, 10.25f, 18, 17, s);
				for (y = -4*s; y <= HEIGHT + 4*s; y++)
					for (x = -4*s; x <= WIDTH + 4*s; x++)
						Check (x - 9, y - 7, x, y, s);
			}

			/* Reject unsafe offsets before the float-to-int cast. */
			Check (FLT_MAX, 0, -16, -16, 4);
			Check (0, -FLT_MAX, -16, -16, 4);
			Check (NAN, 0, -16, -16, 4);
			Check (0, INFINITY, -16, -16, 4);
		}
	}
	return 0;
}
