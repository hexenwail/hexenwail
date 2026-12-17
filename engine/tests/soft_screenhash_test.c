/* FNV-1a test vectors through the software renderer's palette lookup (#944). */
#include <assert.h>
#include "screen.c"

viddef_t vid;
unsigned int d_8to24table[256];

int main (void)
{
	/* Top to bottom: 'bar', 'foo'. Pitch is three, only one pixel visible. */
	byte pixels[] = { 255, 17, 34, 42, 51, 68 };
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
