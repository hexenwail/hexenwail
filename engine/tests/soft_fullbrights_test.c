/*
 * Unit test for engine/h2shared/soft_colormap.h (GitHub #12):
 *   - CM_FullbrightStart bounds/offset/count handling (no 4-byte over-read,
 *     no stale Quake 32-grade offset 8192)
 *   - CM_BuildSoftwareColormap bit-exact identity when enabled, monotonic
 *     64-grade shading for fullbright_start..254 when disabled, strict
 *     preservation of indices < fullbright_start and transparent index 255,
 *     in-place/null/bounds safety, and live toggle round-trip.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "soft_colormap.h"

static int rgb_luma (const unsigned char *pal, int idx)
{
	int	r = (int)pal[idx * 3 + 0];
	int	g = (int)pal[idx * 3 + 1];
	int	b = (int)pal[idx * 3 + 2];
	return 77 * r + 150 * g + 29 * b;
}

static void build_test_palette (unsigned char pal[768])
{
	int	i;

	/* 0..63: clean grayscale ramp from (0,0,0) to (252,252,252) so nearest
	 * RGB matches track luminance smoothly across all 64 grades. */
	for (i = 0; i < 64; i++)
	{
		unsigned char v = (unsigned char)(i * 4);
		pal[i * 3 + 0] = v;
		pal[i * 3 + 1] = v;
		pal[i * 3 + 2] = v;
	}
	/* 64..127: red ramp */
	for (i = 0; i < 64; i++)
	{
		pal[(64 + i) * 3 + 0] = (unsigned char)(i * 4);
		pal[(64 + i) * 3 + 1] = 0;
		pal[(64 + i) * 3 + 2] = 0;
	}
	/* 128..191: green ramp */
	for (i = 0; i < 64; i++)
	{
		pal[(128 + i) * 3 + 0] = 0;
		pal[(128 + i) * 3 + 1] = (unsigned char)(i * 4);
		pal[(128 + i) * 3 + 2] = 0;
	}
	/* 192..223: blue ramp */
	for (i = 0; i < 32; i++)
	{
		pal[(192 + i) * 3 + 0] = 0;
		pal[(192 + i) * 3 + 1] = 0;
		pal[(192 + i) * 3 + 2] = (unsigned char)(i * 8);
	}
	/* 224..254: fullbright test colors (bright white, red, green, blue, orange). */
	for (i = 224; i < 255; i++)
	{
		int	slot = i - 224;
		if (slot % 4 == 0)
		{
			pal[i * 3 + 0] = 240;
			pal[i * 3 + 1] = 240;
			pal[i * 3 + 2] = 240;
		}
		else if (slot % 4 == 1)
		{
			pal[i * 3 + 0] = 240;
			pal[i * 3 + 1] = 0;
			pal[i * 3 + 2] = 0;
		}
		else if (slot % 4 == 2)
		{
			pal[i * 3 + 0] = 0;
			pal[i * 3 + 1] = 240;
			pal[i * 3 + 2] = 0;
		}
		else
		{
			pal[i * 3 + 0] = 0;
			pal[i * 3 + 1] = 0;
			pal[i * 3 + 2] = 240;
		}
	}
	/* 255: transparent key — deliberately place an exact mid-tone match
	 * (120, 0, 0) here to prove CM_NearestPaletteIndex never selects 255! */
	pal[255 * 3 + 0] = 120;
	pal[255 * 3 + 1] = 0;
	pal[255 * 3 + 2] = 0;
}

static void build_quake_style_colormap (unsigned char cmap[CM_TABLE_SIZE + 1], int fbcount)
{
	int	g, i;

	for (g = 0; g < CM_GRADES; g++)
	{
		for (i = 0; i < 256; i++)
		{
			if (i == 255)
				cmap[g * 256 + i] = 255;
			else if (i >= 256 - fbcount)
				cmap[g * 256 + i] = (unsigned char)i;
			else
				/* Recognizable sentinel per (grade, index) for non-fullbrights. */
				cmap[g * 256 + i] = (unsigned char)((i + g) % 224);
		}
	}
	cmap[CM_TABLE_SIZE] = (unsigned char)fbcount;
}

static void test_fullbright_start (void)
{
	unsigned char	*exact;
	unsigned char	*one_more;
	unsigned char	*four_more;

	/* NULL and short/exact-64-row buffers default safely to 255 without over-reading. */
	assert (CM_FullbrightStart (NULL, CM_TABLE_SIZE + 1) == 255);
	assert (CM_FullbrightStart (NULL, 0) == 255);

	exact = (unsigned char *)malloc (CM_TABLE_SIZE);
	assert (exact != NULL);
	memset (exact, 0x20, CM_TABLE_SIZE);
	/* Put a tempting Quake-offset value at byte 8192 (32*256): must be ignored! */
	exact[32 * 256 + 0] = 32;
	exact[32 * 256 + 1] = 0;
	exact[32 * 256 + 2] = 0;
	exact[32 * 256 + 3] = 0;
	/* Under ASan, reading byte 16384 on an exact 16384-byte heap block would trap. */
	assert (CM_FullbrightStart (exact, -1) == 255);
	assert (CM_FullbrightStart (exact, 0) == 255);
	assert (CM_FullbrightStart (exact, 8196) == 255);
	assert (CM_FullbrightStart (exact, CM_TABLE_SIZE) == 255);
	free (exact);

	/* 16385-byte buffer: Hexen II (1), Quake (32), edges (2, 255), bogus (0). */
	one_more = (unsigned char *)malloc (CM_TABLE_SIZE + 1);
	assert (one_more != NULL);
	memset (one_more, 0, CM_TABLE_SIZE);
	/* Plant non-zero junk at the old buggy vid_soft_web.c offset 32*256 (8192). */
	one_more[32 * 256 + 0] = 77;
	one_more[32 * 256 + 1] = 88;
	one_more[32 * 256 + 2] = 99;
	one_more[32 * 256 + 3] = 111;

	one_more[CM_TABLE_SIZE] = 1;
	assert (CM_FullbrightStart (one_more, CM_TABLE_SIZE + 1) == 255);

	one_more[CM_TABLE_SIZE] = 32;
	assert (CM_FullbrightStart (one_more, CM_TABLE_SIZE + 1) == 224);

	one_more[CM_TABLE_SIZE] = 2;
	assert (CM_FullbrightStart (one_more, CM_TABLE_SIZE + 1) == 254);

	one_more[CM_TABLE_SIZE] = 255;
	assert (CM_FullbrightStart (one_more, CM_TABLE_SIZE + 1) == 1);

	/* Bogus count 0 falls back to 255 (never 256). */
	one_more[CM_TABLE_SIZE] = 0;
	assert (CM_FullbrightStart (one_more, CM_TABLE_SIZE + 1) == 255);
	free (one_more);

	/* 16388-byte buffer: must read ONLY 1 byte at 16384, not a 4-byte int. */
	four_more = (unsigned char *)malloc (CM_TABLE_SIZE + 4);
	assert (four_more != NULL);
	memset (four_more, 0, CM_TABLE_SIZE);
	four_more[CM_TABLE_SIZE + 0] = 32;
	four_more[CM_TABLE_SIZE + 1] = 0xAA;
	four_more[CM_TABLE_SIZE + 2] = 0x55;
	four_more[CM_TABLE_SIZE + 3] = 0x7F;
	assert (CM_FullbrightStart (four_more, CM_TABLE_SIZE + 4) == 224);
	free (four_more);
}

static void test_build_colormap (void)
{
	unsigned char	pal[768];
	unsigned char	src[CM_TABLE_SIZE + 1];
	unsigned char	dst[CM_TABLE_SIZE];
	unsigned char	inplace[CM_TABLE_SIZE];
	int		g, i;

	build_test_palette (pal);
	build_quake_style_colormap (src, 32);

	/* 1. enable_fullbrights != 0: bit-for-bit identical to src. */
	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, pal, 224, 1);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, pal, 224, -1);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	/* 2. Hexen II fullbright_start == 255 with enable_fullbrights == 0:
	 *    still bit-for-bit identical (index 255 is transparent, never shaded). */
	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, pal, 255, 0);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	/* 3. enable_fullbrights == 0 with fullbright_start == 224: */
	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, pal, 224, 0);

	for (g = 0; g < CM_GRADES; g++)
	{
		/* 0..223 preserved verbatim from src. */
		for (i = 0; i < 224; i++)
			assert (dst[g * 256 + i] == src[g * 256 + i]);

		/* Index 255 (transparent) preserved verbatim from src. */
		assert (dst[g * 256 + 255] == 255);

		/* Shaded fullbright entries 224..254 must never output transparent index 255. */
		for (i = 224; i < 255; i++)
			assert (dst[g * 256 + i] != 255);
	}

	/* Monotonic darkening from grade 0 (brightest) -> grade 31 (normal) -> grade 63 (darkest). */
	for (i = 224; i < 255; i++)
	{
		int	prev_luma = rgb_luma (pal, dst[0 * 256 + i]);
		int	mid_idx = dst[31 * 256 + i];
		int	dark_idx = dst[63 * 256 + i];

		/* Normal lighting grade (31) matches the original color's RGB exactly. */
		assert (pal[mid_idx * 3 + 0] == pal[i * 3 + 0]);
		assert (pal[mid_idx * 3 + 1] == pal[i * 3 + 1]);
		assert (pal[mid_idx * 3 + 2] == pal[i * 3 + 2]);

		/* Darkest grade (63) resolves to pure black (0, 0, 0). */
		assert (pal[dark_idx * 3 + 0] == 0);
		assert (pal[dark_idx * 3 + 1] == 0);
		assert (pal[dark_idx * 3 + 2] == 0);

		/* Strictly brighter at normal/bright grades than pitch dark. */
		assert (rgb_luma (pal, mid_idx) > rgb_luma (pal, dark_idx));
		assert (prev_luma >= rgb_luma (pal, mid_idx));

		for (g = 1; g < CM_GRADES; g++)
		{
			int	cur_luma = rgb_luma (pal, dst[g * 256 + i]);
			assert (cur_luma <= prev_luma);
			prev_luma = cur_luma;
		}
	}

	/* 4. Live toggle round-trip into same destination buffer: 0 -> 1 restores exact src. */
	CM_BuildSoftwareColormap (dst, src, pal, 224, 1);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	/* 5. In-place call (dst == src) matches out-of-place result. */
	memcpy (inplace, src, CM_TABLE_SIZE);
	CM_BuildSoftwareColormap (inplace, inplace, pal, 224, 0);
	CM_BuildSoftwareColormap (dst, src, pal, 224, 0);
	assert (memcmp (inplace, dst, CM_TABLE_SIZE) == 0);

	/* 6. Adversarial / boundary inputs: NULLs and out-of-range fullbright_start. */
	CM_BuildSoftwareColormap (NULL, src, pal, 224, 0);
	CM_BuildSoftwareColormap (dst, NULL, pal, 224, 0);

	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, NULL, 224, 0);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	memset (dst, 0xCC, sizeof (dst));
	CM_BuildSoftwareColormap (dst, src, pal, 999, 0);
	assert (memcmp (dst, src, CM_TABLE_SIZE) == 0);

	/* Negative fullbright_start clamps to 0 and still preserves index 255. */
	CM_BuildSoftwareColormap (dst, src, pal, -5, 0);
	for (g = 0; g < CM_GRADES; g++)
	{
		assert (dst[g * 256 + 255] == 255);
		for (i = 0; i < 255; i++)
			assert (dst[g * 256 + i] != 255);
	}

	/* 7. Explicit transparent-exclusion test: place a UNIQUE exact RGB
	 *    match at index 255 that no index in 0..254 shares. At grade 47
	 *    (scale_num = 16 -> 0.5x), fullbright index 224 with RGB
	 *    (240, 100, 200) shades to (120, 50, 100) -- distance 0 to index
	 *    255, far from every entry in 0..254. Index 255 MUST NOT be picked. */
	{
		unsigned char	excl_pal[768];
		memset (excl_pal, 0, sizeof (excl_pal));
		excl_pal[224 * 3 + 0] = 240;
		excl_pal[224 * 3 + 1] = 100;
		excl_pal[224 * 3 + 2] = 200;
		excl_pal[255 * 3 + 0] = 120;
		excl_pal[255 * 3 + 1] = 50;
		excl_pal[255 * 3 + 2] = 100;
		CM_BuildSoftwareColormap (dst, src, excl_pal, 224, 0);
		assert (dst[47 * 256 + 224] != 255);
		assert (dst[47 * 256 + 255] == 255);
	}
}

int main (void)
{
	test_fullbright_start ();
	test_build_colormap ();
	printf ("PASS: soft_fullbrights_test\n");
	return 0;
}
