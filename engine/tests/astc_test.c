/*
 * astc_test.c -- unit tests for engine/h2shared/gl_astc.h (#1304 T1).
 *
 * Verifies all 28 KHR_texture_compression_astc_ldr 2D internal formats
 * (14 block footprints x linear RGBA / sRGB8_ALPHA8), exact block dimensions,
 * exact mip payload byte sizes across POT / NPOT / 1x1 / large dimensions,
 * and rejection of non-ASTC and invalid inputs.
 */

#include <stdio.h>
#include <stdlib.h>

#include "gl_astc.h"

static int failures;

static void check (int cond, const char *msg)
{
	if (!cond)
	{
		fprintf (stderr, "FAIL: %s\n", msg);
		failures++;
	}
}

typedef struct
{
	unsigned int	rgba_enum;
	unsigned int	srgb_enum;
	int		bw;
	int		bh;
	const char	*name;
} astc_case_t;

static const astc_case_t astc_cases[] =
{
	{ GL_COMPRESSED_RGBA_ASTC_4x4_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR,    4,  4, "4x4"   },
	{ GL_COMPRESSED_RGBA_ASTC_5x4_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR,    5,  4, "5x4"   },
	{ GL_COMPRESSED_RGBA_ASTC_5x5_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR,    5,  5, "5x5"   },
	{ GL_COMPRESSED_RGBA_ASTC_6x5_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR,    6,  5, "6x5"   },
	{ GL_COMPRESSED_RGBA_ASTC_6x6_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR,    6,  6, "6x6"   },
	{ GL_COMPRESSED_RGBA_ASTC_8x5_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR,    8,  5, "8x5"   },
	{ GL_COMPRESSED_RGBA_ASTC_8x6_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR,    8,  6, "8x6"   },
	{ GL_COMPRESSED_RGBA_ASTC_8x8_KHR,   GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR,    8,  8, "8x8"   },
	{ GL_COMPRESSED_RGBA_ASTC_10x5_KHR,  GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR,  10,  5, "10x5"  },
	{ GL_COMPRESSED_RGBA_ASTC_10x6_KHR,  GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR,  10,  6, "10x6"  },
	{ GL_COMPRESSED_RGBA_ASTC_10x8_KHR,  GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR,  10,  8, "10x8"  },
	{ GL_COMPRESSED_RGBA_ASTC_10x10_KHR, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR, 10, 10, "10x10" },
	{ GL_COMPRESSED_RGBA_ASTC_12x10_KHR, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR, 12, 10, "12x10" },
	{ GL_COMPRESSED_RGBA_ASTC_12x12_KHR, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR, 12, 12, "12x12" },
};

static void test_all_formats (void)
{
	static const int dims[][2] =
	{
		{ 1, 1 },
		{ 3, 2 },
		{ 4, 4 },
		{ 5, 4 },
		{ 7, 13 },
		{ 13, 9 },
		{ 20, 13 },
		{ 64, 64 },
		{ 255, 129 },
		{ 1024, 512 },
		{ 4096, 4096 },
	};
	size_t i, j;

	check (sizeof(astc_cases) / sizeof(astc_cases[0]) == 14, "14 standard KHR ASTC 2D footprints");

	for (i = 0; i < sizeof(astc_cases) / sizeof(astc_cases[0]); i++)
	{
		unsigned int fmts[2];
		int k;

		check (astc_cases[i].rgba_enum == 0x93B0u + (unsigned int)i, "contiguous linear RGBA ASTC enum");
		check (astc_cases[i].srgb_enum == 0x93D0u + (unsigned int)i, "contiguous sRGB ASTC enum");

		fmts[0] = astc_cases[i].rgba_enum;
		fmts[1] = astc_cases[i].srgb_enum;

		for (k = 0; k < 2; k++)
		{
			int bw = -1, bh = -1;

			check (ASTC_IsFormat (fmts[k]) == 1, "ASTC_IsFormat accepts valid format");
			check (ASTC_BlockDims (fmts[k], &bw, &bh) == 1, "ASTC_BlockDims returns 1");
			check (bw == astc_cases[i].bw && bh == astc_cases[i].bh, "ASTC_BlockDims exact footprint");

			/* Single-pointer NULL safety */
			bw = -1;
			check (ASTC_BlockDims (fmts[k], &bw, NULL) == 1 && bw == astc_cases[i].bw,
			       "ASTC_BlockDims handles bh == NULL");
			bh = -1;
			check (ASTC_BlockDims (fmts[k], NULL, &bh) == 1 && bh == astc_cases[i].bh,
			       "ASTC_BlockDims handles bw == NULL");

			for (j = 0; j < sizeof(dims) / sizeof(dims[0]); j++)
			{
				int w = dims[j][0];
				int h = dims[j][1];
				size_t cols = (size_t)((w + astc_cases[i].bw - 1) / astc_cases[i].bw);
				size_t rows = (size_t)((h + astc_cases[i].bh - 1) / astc_cases[i].bh);
				size_t expect = cols * rows * 16u;
				size_t got = ASTC_MipBytes (fmts[k], w, h);

				check (got == expect, "ASTC_MipBytes matches ceil(w/bw)*ceil(h/bh)*16");
			}

			check (ASTC_MipBytes (fmts[k], 0, 16) == 0, "ASTC_MipBytes rejects width 0");
			check (ASTC_MipBytes (fmts[k], 16, 0) == 0, "ASTC_MipBytes rejects height 0");
			check (ASTC_MipBytes (fmts[k], -4, 4) == 0, "ASTC_MipBytes rejects negative width");
		}
	}
}

static void test_non_astc_rejected (void)
{
	static const unsigned int bad[] =
	{
		0,
		0x83F0u, /* DXT1 RGB */
		0x83F1u, /* DXT1 RGBA */
		0x83F2u, /* DXT3 */
		0x83F3u, /* DXT5 */
		0x8DBBu, /* RGTC1 */
		0x8DBDu, /* RGTC2 */
		0x8E8Cu, /* BPTC UNORM */
		0x8E8Du, /* BPTC SRGB */
		0x93AFu, /* one below RGBA_ASTC_4x4 */
		0x93BEu, /* one above RGBA_ASTC_12x12 */
		0x93CFu, /* one below SRGB_ASTC_4x4 */
		0x93DEu, /* one above SRGB_ASTC_12x12 */
		0x93C0u, /* reserved 3D ASTC range (not LDR 2D) */
	};
	size_t i;

	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
	{
		int bw = 4, bh = 4;

		check (ASTC_IsFormat (bad[i]) == 0, "ASTC_IsFormat rejects non-ASTC");
		check (ASTC_BlockDims (bad[i], &bw, &bh) == 0, "ASTC_BlockDims rejects non-ASTC");
		check (bw == 4 && bh == 4, "ASTC_BlockDims preserves outputs on non-ASTC");
		check (ASTC_MipBytes (bad[i], 64, 64) == 0, "ASTC_MipBytes returns 0 on non-ASTC");
	}
}

static void test_mip_chain_examples (void)
{
	/* ASTC 8x8 on 20x13 mip chain: 20x13 -> 10x6 -> 5x3 -> 2x1 -> 1x1 */
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_8x8_KHR, 20, 13) == 3u * 2u * 16u, "8x8 20x13 = 96B");
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_8x8_KHR, 10, 6) == 2u * 1u * 16u, "8x8 10x6 = 32B");
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_8x8_KHR, 5, 3) == 1u * 1u * 16u, "8x8 5x3 = 16B");
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_8x8_KHR, 2, 1) == 1u * 1u * 16u, "8x8 2x1 = 16B");
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_8x8_KHR, 1, 1) == 1u * 1u * 16u, "8x8 1x1 = 16B");

	/* Asymmetric footprint 5x4 on 13x9 vs 9x13 */
	check (ASTC_MipBytes (GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR, 13, 9) == 3u * 3u * 16u,
	       "5x4 sRGB 13x9 = 144B");
	check (ASTC_MipBytes (GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR, 9, 13) == 2u * 4u * 16u,
	       "5x4 sRGB 9x13 = 128B");

	/* 12x12 on 1024x1024: ceil(1024/12)=86 -> 86*86*16 = 118336B */
	check (ASTC_MipBytes (GL_COMPRESSED_RGBA_ASTC_12x12_KHR, 1024, 1024) == 86u * 86u * 16u,
	       "12x12 1024x1024 = 118336B");
}

int main (void)
{
	test_all_formats ();
	test_non_astc_rejected ();
	test_mip_chain_examples ();

	if (failures)
	{
		fprintf (stderr, "astc_test: %d failure(s)\n", failures);
		return 1;
	}
	printf ("astc_test: all 28 KHR ASTC LDR 2D formats passed\n");
	return 0;
}
