/* Software console crop, stretch and compositing (#1044). */
#include <assert.h>
#include "draw_soft_web.c"

viddef_t vid;
qboolean con_forcedup;
cvar_t scr_contrans;
static byte palette[768], blend[65536];
byte *host_basepal = palette, *mainTransTable = blend;

enum { WIDTH = 5, HEIGHT = 9, STRIDE = 8, BACK = 200 };

static void Check (const qpic_t *pic, int lines, const int *rows, int scale, int tint)
{
	static const int columns[WIDTH] = {0, 0, 1, 1, 2};
	byte pixels[HEIGHT * STRIDE];
	int x, y;

	memset (pixels, BACK, sizeof(pixels));
	vid.conbuffer = pixels;
	Draw_SoftConsolePic (pic, lines);
	for (y = 0; y < HEIGHT; y++)
		for (x = 0; x < STRIDE; x++)
		{
			int expected = BACK;
			/* The tinted cases use half coverage, a screen-space checkerboard. */
			if (rows && y < lines && x < WIDTH && (!tint || !((x + y) & 1)))
				expected = (1 + rows[y] * 3 + columns[x]) * scale + tint;
			assert (pixels[y * STRIDE + x] == expected);
		}
}

int main (void)
{
	static const int full[] = {0, 0, 1, 2, 3, 3, 4, 5, 6};
	static const int fit[] = {0, 2, 3, 4, 6};
	qpic_t *pic = malloc (sizeof(*pic) + 3 * 7);
	byte *data = pic->data;
	int i;

	pic->width = 3;
	pic->height = 7;
	for (i = 0; i < 21; i++)
		data[i] = i + 1;
	for (i = 0; i < 256; i++)
	{
		memset (palette + 3 * i, i, 3);
		blend[(BACK << 8) + i] = i + 50;
		blend[(i << 8) + BACK] = i + 100;
	}
	vid.conwidth = WIDTH;
	vid.conheight = HEIGHT;
	vid.conrowbytes = STRIDE;
	scr_conalpha.value = scr_conbrightness.value = 1;
	Check (pic, 1, full + 8, 1, 0);
	Check (pic, 5, full + 4, 1, 0);
	Check (pic, HEIGHT, full, 1, 0);
	gl_constretch.integer = 1;
	Check (pic, 0, NULL, 1, 0);
	Check (pic, 1, fit + 2, 1, 0);
	Check (pic, 5, fit, 1, 0);
	Check (pic, HEIGHT, full, 1, 0);

	gl_constretch.integer = -1;
	scr_conalpha.value = 0.5f;
	scr_conbrightness.value = 2;
	scr_contrans.integer = 1;
	Check (pic, 5, fit, 2, 50);
	scr_contrans.integer = 2;
	Check (pic, 5, fit, 2, 100);
	scr_conalpha.value = 0;
	Check (pic, 5, NULL, 1, 0);
	con_forcedup = true;
	Check (pic, 5, fit, 2, 0);
	Check (pic, HEIGHT, full, 2, 0);
	free (pic);
	return 0;
}
