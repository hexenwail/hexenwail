/* Software screenshots and FNV-1a through the live palette (#1038, #944). */
#include <assert.h>
#include "screen.c"

viddef_t vid;
unsigned int d_8to24table[256];

static void TestScreenshots (void)
{
	/* Odd visible width, two bytes of bright padding per row. Include
	 * both ends of the PCX escape range and a transparent sprite index. */
	byte pixels[] = { 255, 42, 192, 255, 255, 42, 192, 42, 255, 255 };
	const byte rgb[] = { 1,2,3, 4,5,6, 7,8,9, 4,5,6, 7,8,9, 4,5,6 };
	const byte bgr[] = { 3,2,1, 6,5,4, 9,8,7, 6,5,4, 9,8,7, 6,5,4 };
	const byte rows[] = { 0xc1,255, 42, 0xc1,192, 0, 42, 0xc1,192, 42, 0, 0x0c };
	byte packed[sizeof(rgb)], tga[18 + sizeof(bgr)];
	byte *pcx = malloc (128 + sizeof(rows) + 768);
	const byte *palette;

	assert (pcx);
	vid.buffer = pixels;
	vid.rowbytes = 5;
	vid.width = 3;
	vid.height = 2;
	d_8to24table[255] = 0x00030201u;
	d_8to24table[42] = 0xff060504u;
	d_8to24table[192] = 0xff090807u;

	SCR_PackScreen (packed, false);
	assert (!memcmp (packed, rgb, sizeof(rgb)));
	SCR_PackScreen (tga, true);
	assert (tga[2] == 2 && tga[12] == 3 && tga[14] == 2);
	assert (tga[16] == 24 && tga[17] == 0x20);
	assert (!memcmp (tga + 18, bgr, sizeof(bgr)));

	assert (SCR_EncodePCX ((pcx_t *)pcx) == 128 + sizeof(rows) + 768);
	assert (pcx[8] == 2 && pcx[10] == 1 && pcx[66] == 4 && pcx[67] == 0);
	assert (!memcmp (pcx + 128, rows, sizeof(rows)));
	palette = pcx + 128 + sizeof(rows);
	assert (!memcmp (palette + 255 * 3, rgb, 3));
	assert (!memcmp (palette + 42 * 3, rgb + 3, 3));
	assert (!memcmp (palette + 192 * 3, rgb + 6, 3));
	free (pcx);
}

int main (void)
{
	/* Top to bottom: 'bar', 'foo'. Pitch is three, only one pixel visible. */
	byte pixels[] = { 255, 17, 34, 42, 51, 68 };
	TestScreenshots ();
	vid.buffer = pixels;
	vid.rowbytes = 3;
	vid.width = 1;
	vid.height = 2;
	d_8to24table[255] = 0x00726162u;
	d_8to24table[42] = 0xff6f6f66u;
	assert (SCR_FrameHash () == 0xbf9cf968u); /* foobar */

	/* Now the same RGB stream in one horizontal run. */
	vid.width = 2;
	vid.height = 1;
	pixels[0] = 42;
	pixels[1] = 255;
	d_8to24table[255] |= 0xff000000u;
	assert (SCR_FrameHash () == 0xbf9cf968u);

	/* Changing a palette colour must count without changing the indices. */
	vid.width = 1;
	assert (SCR_FrameHash () == 0xa9f37ed7u); /* foo */
	d_8to24table[42] = d_8to24table[255];
	assert (SCR_FrameHash () == 0x76b77d1au); /* bar */
	return 0;
}
