/* Exercise the software crosshair against a padded framebuffer (#889). */
#include <assert.h>
#include <float.h>
#include <math.h>
#include "draw.c"

viddef_t vid;
vrect_t scr_vrect;
cvar_t crosshair, crosshaircolor, cl_crossx, cl_crossy;
int draw_canvas_x, draw_canvas_y, r_pixbytes, trans_level;
unsigned short d_8to16table[256];
byte *mainTransTable;

enum { WIDTH = 19, HEIGHT = 15, STRIDE = 22, GUARD = 8, COLOR = 42 };
static unsigned short pixels[(HEIGHT + 2*GUARD) * STRIDE];
static unsigned short expected[(HEIGHT + 2*GUARD) * STRIDE];

static void Check (float offset_x, float offset_y, int cx, int cy)
{
	int x, y;

	memset (pixels, 0, sizeof(pixels));
	memset (expected, 0, sizeof(expected));
	cl_crossx.value = offset_x;
	cl_crossy.value = offset_y;
	Draw_Crosshair ();

	/* Only the visible intersection may change, never padding or guards. */
	for (y = 0; y < HEIGHT; y++)
	{
		for (x = 0; x < WIDTH; x++)
		{
			int dx = abs(x - cx), dy = abs(y - cy);
			int i = (y + GUARD)*STRIDE + x;
			if ((dx && dy) || (dx + dy != 1 && dx + dy != 3))
				continue;
			if (r_pixbytes == 1)
				((byte *)expected)[i] = COLOR;
			else
				expected[i] = d_8to16table[COLOR];
		}
	}
	assert (!memcmp (pixels, expected, sizeof(pixels)));
}

int main (void)
{
	int x, y;

	vid.width = vid.conwidth = WIDTH;
	vid.height = vid.conheight = HEIGHT;
	scr_vrect.x = 1;
	scr_vrect.y = 2;
	scr_vrect.width = 13;
	scr_vrect.height = 9;
	crosshaircolor.integer = COLOR;
	d_8to16table[COLOR] = 0x1234;
	for (r_pixbytes = 1; r_pixbytes <= 2; r_pixbytes++)
	{
		vid.conrowbytes = STRIDE * r_pixbytes;
		vid.conbuffer = (byte *)pixels + GUARD * vid.conrowbytes;
		crosshair.integer = 2;
		draw_canvas_x = draw_canvas_y = 0;
		Check (0, 0, 7, 6);
		draw_canvas_x = 2;
		draw_canvas_y = 1;
		for (y = -4; y <= HEIGHT + 3; y++)
			for (x = -4; x <= WIDTH + 3; x++)
				Check (x - 9, y - 7, x, y);

		/* Both reticles must reject these before the float-to-int cast. */
		for (; crosshair.integer; crosshair.integer--)
		{
			Check (FLT_MAX, 0, -10, -10);
			Check (0, -FLT_MAX, -10, -10);
			Check (NAN, 0, -10, -10);
			Check (0, INFINITY, -10, -10);
		}
	}
	return 0;
}
