/* Software demo bar (#891): text and rail use the same screen-space fade. */
#include <assert.h>
#include "draw.c"

viddef_t vid;
int draw_canvas_x, draw_canvas_y, r_pixbytes, trans_level;
unsigned short d_8to16table[256];
static byte blend[65536], charset[256*128];
byte *mainTransTable = blend;

static void CheckFade (float alpha, int top, int ink)
{
	unsigned short pixels[24*12];
	int x, y;

	memset (pixels, 0, sizeof(pixels));
	vid.conbuffer = (byte *)pixels;
	vid.conrowbytes = 24*r_pixbytes;
	Draw_SetCharacterAlpha (alpha);
	Draw_String (0, top - draw_canvas_y, "1");
	Draw_Character (8, top - draw_canvas_y, 257);
	for (y = 0; y < vid.height; y++)
	{
		for (x = 0; x < 24; x++)
		{
			int i = y*24 + x;
			int actual = r_pixbytes == 1 ? vid.conbuffer[i] : pixels[i];
			int visible = x >= 3 && x < 19 && y >= top && y < top + 8;
			/* Each glyph has a transparent first column. A half fade
			 * leaves a checkerboard anchored to the screen, not the glyph. */
			if (x == 3 || x == 11 || alpha == 0 || (alpha == 0.5f && ((x+y) & 1)))
				visible = 0;
			assert (actual == (visible ? ink : 0));
		}
	}
}

int main (void)
{
	int y;

	vid.width = 20;
	vid.height = 12;
	draw_canvas_x = 3;
	draw_canvas_y = 2;
	draw_chars = charset;
	for (y = 0; y < 8; y++)
	{
		memset (charset + (8+y)*256 + 17*8 + 1, 42, 7); /* '1' */
		memset (charset + (64+y)*256 + 8 + 1, 42, 7); /* progress rail */
	}
	blend[42] = 43;
	blend[42 << 8] = 44;
	d_8to16table[42] = 0x4321;
	for (r_pixbytes = 1; r_pixbytes <= 2; r_pixbytes++)
	{
		int ink = r_pixbytes == 1 ? 42 : 0x4321;
		CheckFade (0.5f, 2, ink);
		CheckFade (0.5f, -3, ink);
		CheckFade (0, 2, ink);
		CheckFade (1, 2, ink);
	}
	r_pixbytes = 1;
	trans_level = 1;
	CheckFade (0.5f, 2, 43);
	trans_level = 2;
	CheckFade (0.5f, 2, 44);
	return 0;
}
