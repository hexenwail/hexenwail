/* SPDX-License-Identifier: GPL-2.0-or-later
 * hdr_lightmap_test.c -- standalone unit + ASan/UBSan + fuzz suite for lm_hdr.h (#1304 L5)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm_hdr.h"

static int fails;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		fprintf (stderr, "FAIL %d: ", __LINE__); \
		fprintf (stderr, __VA_ARGS__); \
		fprintf (stderr, "\n"); \
		fails++; \
	} \
} while (0)

static uint32_t rng_state = 0x130455AAu;

static uint32_t rng_u32 (void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static float rng_float01 (void)
{
	return (float)(rng_u32 () & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

static void test_format_parsing (void)
{
	CHECK (LM_HDR_ParseFormat (NULL) == LM_HDR_FMT_AUTO, "NULL -> auto");
	CHECK (LM_HDR_ParseFormat ("") == LM_HDR_FMT_AUTO, "empty -> auto");
	CHECK (LM_HDR_ParseFormat ("auto") == LM_HDR_FMT_AUTO, "auto -> auto");
	CHECK (LM_HDR_ParseFormat ("AUTO") == LM_HDR_FMT_AUTO, "AUTO -> auto");

	CHECK (LM_HDR_ParseFormat ("rgb9e5") == LM_HDR_FMT_RGB9_E5, "rgb9e5");
	CHECK (LM_HDR_ParseFormat ("RGB9E5") == LM_HDR_FMT_RGB9_E5, "RGB9E5");
	CHECK (LM_HDR_ParseFormat ("e5bgr9") == LM_HDR_FMT_RGB9_E5, "e5bgr9");
	CHECK (LM_HDR_ParseFormat ("rgb9_e5") == LM_HDR_FMT_RGB9_E5, "rgb9_e5");
	CHECK (LM_HDR_ParseFormat ("GL_RGB9_E5") == LM_HDR_FMT_RGB9_E5, "GL_RGB9_E5");

	CHECK (LM_HDR_ParseFormat ("rgba16f") == LM_HDR_FMT_RGBA16F, "rgba16f");
	CHECK (LM_HDR_ParseFormat ("RGBA16F") == LM_HDR_FMT_RGBA16F, "RGBA16F");
	CHECK (LM_HDR_ParseFormat ("GL_RGBA16F") == LM_HDR_FMT_RGBA16F, "GL_RGBA16F");
	CHECK (LM_HDR_ParseFormat ("fp16") == LM_HDR_FMT_RGBA16F, "fp16");

	CHECK (LM_HDR_ParseFormat ("rgba8") == LM_HDR_FMT_RGBA8, "rgba8");
	CHECK (LM_HDR_ParseFormat ("rgba") == LM_HDR_FMT_RGBA8, "rgba");
	CHECK (LM_HDR_ParseFormat ("GL_RGBA") == LM_HDR_FMT_RGBA8, "GL_RGBA");
	CHECK (LM_HDR_ParseFormat ("GL_RGBA8") == LM_HDR_FMT_RGBA8, "GL_RGBA8");
	CHECK (LM_HDR_ParseFormat ("ldr") == LM_HDR_FMT_RGBA8, "ldr");

	CHECK (LM_HDR_ParseFormat ("rgb9e5x") == -1, "trailing char rejected");
	CHECK (LM_HDR_ParseFormat ("l8") == -1, "unknown format rejected");
	CHECK (LM_HDR_ParseFormat ("rgba32f") == -1, "unsupported format rejected");

	/* Resolution matrix: (parsed, has_hdr_data, is_sdlgpu) */
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_AUTO, 0, 0) == LM_HDR_FMT_RGBA8, "auto LDR GL -> RGBA8");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_AUTO, 0, 1) == LM_HDR_FMT_RGBA8, "auto LDR SDL_GPU -> RGBA8");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_AUTO, 1, 0) == LM_HDR_FMT_RGB9_E5, "auto HDR GL -> RGB9_E5");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_AUTO, 1, 1) == LM_HDR_FMT_RGBA16F, "auto HDR SDL_GPU -> RGBA16F");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGB9_E5, 0, 0) == LM_HDR_FMT_RGB9_E5, "force rgb9e5 GL");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGB9_E5, 0, 1) == LM_HDR_FMT_RGBA16F, "force rgb9e5 SDL_GPU upgrades to RGBA16F");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGBA16F, 0, 0) == LM_HDR_FMT_RGBA16F, "force rgba16f GL");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGBA16F, 1, 1) == LM_HDR_FMT_RGBA16F, "force rgba16f SDL_GPU");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGBA8, 1, 0) == LM_HDR_FMT_RGBA8, "force rgba8 on HDR GL");
	CHECK (LM_HDR_ResolveFormat (LM_HDR_FMT_RGBA8, 1, 1) == LM_HDR_FMT_RGBA8, "force rgba8 on HDR SDL_GPU");

	CHECK (LM_HDR_FormatBytes (LM_HDR_FMT_RGBA8) == 4, "RGBA8 bpp");
	CHECK (LM_HDR_FormatBytes (LM_HDR_FMT_RGB9_E5) == 4, "RGB9_E5 bpp");
	CHECK (LM_HDR_FormatBytes (LM_HDR_FMT_RGBA16F) == 8, "RGBA16F bpp");
	CHECK (strcmp (LM_HDR_FormatName (LM_HDR_FMT_RGBA8), "RGBA8") == 0, "name RGBA8");
	CHECK (strcmp (LM_HDR_FormatName (LM_HDR_FMT_RGB9_E5), "RGB9_E5") == 0, "name RGB9_E5");
	CHECK (strcmp (LM_HDR_FormatName (LM_HDR_FMT_RGBA16F), "RGBA16F") == 0, "name RGBA16F");
}

static void test_e5bgr9_vectors (void)
{
	float rgb[3];
	uint32_t w;

	/* Zero */
	CHECK (LM_HDR_PackE5BGR9 (0.0f, 0.0f, 0.0f) == 0u, "pack zero");
	LM_HDR_UnpackE5BGR9 (0u, rgb);
	CHECK (rgb[0] == 0.0f && rgb[1] == 0.0f && rgb[2] == 0.0f, "unpack zero");

	/* Reference vector matching test_bspx.py: (1.0, 0.5, 0.25) == 0x81010100 */
	w = LM_HDR_PackE5BGR9 (1.0f, 0.5f, 0.25f);
	CHECK (w == 0x81010100u, "pack (1, 0.5, 0.25) got 0x%08x", w);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (rgb[0] == 1.0f && rgb[1] == 0.5f && rgb[2] == 0.25f,
	       "unpack (1, 0.5, 0.25) got %g %g %g", rgb[0], rgb[1], rgb[2]);

	/* HDR overbright (4.0, 2.0, 0.5) and (16.0, 0.125, 0.0) */
	w = LM_HDR_PackE5BGR9 (4.0f, 2.0f, 0.5f);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (rgb[0] == 4.0f && rgb[1] == 2.0f && rgb[2] == 0.5f,
	       "HDR (4, 2, 0.5) got %g %g %g", rgb[0], rgb[1], rgb[2]);

	w = LM_HDR_PackE5BGR9 (16.0f, 0.125f, 0.0f);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (rgb[0] == 16.0f && rgb[1] == 0.125f && rgb[2] == 0.0f,
	       "HDR (16, 0.125, 0) got %g %g %g", rgb[0], rgb[1], rgb[2]);

	/* Max representable 65408.0 */
	w = LM_HDR_PackE5BGR9 (65408.0f, 65408.0f, 65408.0f);
	CHECK (w == ((31u << 27) | (511u << 18) | (511u << 9) | 511u), "pack max 0x%08x", w);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (rgb[0] == 65408.0f && rgb[1] == 65408.0f && rgb[2] == 65408.0f, "unpack max");

	/* Rounding carry across exponent boundary: 511.5 * 2^-8 -> 2.0 */
	w = LM_HDR_PackE5BGR9 (511.5f / 256.0f, 0.0f, 0.0f);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (fabsf (rgb[0] - 2.0f) < 1e-6f, "exponent carry got %g", rgb[0]);

	/* Dark precision well below 8-bit 1/255 */
	w = LM_HDR_PackE5BGR9 (0.001f, 0.0005f, 0.00025f);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (fabsf (rgb[0] - 0.001f) < 1e-5f &&
	       fabsf (rgb[1] - 0.0005f) < 1e-5f &&
	       fabsf (rgb[2] - 0.00025f) < 1e-5f,
	       "dark precision got %g %g %g", rgb[0], rgb[1], rgb[2]);

	/* Sanitization: negative, NaN, Inf, huge */
	w = LM_HDR_PackE5BGR9 (-5.0f, NAN, -INFINITY);
	CHECK (w == 0u, "neg/NaN/-Inf -> 0, got 0x%08x", w);
	w = LM_HDR_PackE5BGR9 (INFINITY, 1e20f, 0.0f);
	LM_HDR_UnpackE5BGR9 (w, rgb);
	CHECK (rgb[0] == 65408.0f && rgb[1] == 65408.0f && rgb[2] == 0.0f,
	       "Inf/huge clamp got %g %g %g", rgb[0], rgb[1], rgb[2]);
}

static void test_half_float (void)
{
	uint16_t h4[4];

	CHECK (LM_HDR_FloatToHalf (0.0f) == 0x0000u, "half 0");
	CHECK (LM_HDR_FloatToHalf (-1.0f) == 0x0000u, "half neg");
	CHECK (LM_HDR_FloatToHalf (NAN) == 0x0000u, "half NaN");
	CHECK (LM_HDR_FloatToHalf (0.5f) == 0x3800u, "half 0.5");
	CHECK (LM_HDR_FloatToHalf (1.0f) == 0x3C00u, "half 1.0");
	CHECK (LM_HDR_FloatToHalf (2.0f) == 0x4000u, "half 2.0");
	CHECK (LM_HDR_FloatToHalf (4.0f) == 0x4400u, "half 4.0");
	CHECK (LM_HDR_FloatToHalf (65504.0f) == 0x7BFFu, "half max");
	CHECK (LM_HDR_FloatToHalf (INFINITY) == 0x7BFFu, "half +Inf clamps to finite max");
	CHECK (LM_HDR_FloatToHalf (1.0f / 16384.0f) == 0x0400u, "half min normal 2^-14");
	CHECK (LM_HDR_FloatToHalf (1.0f / 16777216.0f) == 0x0001u, "half min subnormal 2^-24");

	LM_HDR_PackRGBA16F (h4, 4.0f, 2.0f, 0.5f, 1.0f);
	CHECK (LM_HDR_HalfToFloat (h4[0]) == 4.0f &&
	       LM_HDR_HalfToFloat (h4[1]) == 2.0f &&
	       LM_HDR_HalfToFloat (h4[2]) == 0.5f &&
	       LM_HDR_HalfToFloat (h4[3]) == 1.0f,
	       "RGBA16F pack/unpack");
}

static void test_fuzz_and_bounds (void)
{
	int i;
	unsigned char *raw;
	unsigned int *words;

	/* Overflow / bounds checks */
	CHECK (!LM_HDR_SamplesFit (0), "0 samples rejected");
	CHECK (!LM_HDR_SamplesFit (-1), "-1 samples rejected");
	CHECK (!LM_HDR_SamplesFit (INT_MAX), "INT_MAX samples rejected");
	CHECK (!LM_HDR_SamplesFit ((long)((INT_MAX - 64) / 4) + 1), "1 past limit rejected");
	CHECK (LM_HDR_SamplesFit ((long)((INT_MAX - 64) / 4)), "exact limit accepted");
	CHECK (LM_HDR_SamplesFit (1), "1 sample accepted");

	/* Unaligned little-endian copy under ASan (exact-sized heap buffer +1 offset) */
	raw = (unsigned char *) malloc (1 + 4 * 16);
	words = (unsigned int *) malloc (sizeof(unsigned int) * 16);
	CHECK (raw && words, "malloc");
	for (i = 0; i < 16; i++)
	{
		uint32_t v = 0x10203040u + (uint32_t)i * 0x01030507u;
		raw[1 + i * 4 + 0] = (unsigned char)(v & 0xFFu);
		raw[1 + i * 4 + 1] = (unsigned char)((v >> 8) & 0xFFu);
		raw[1 + i * 4 + 2] = (unsigned char)((v >> 16) & 0xFFu);
		raw[1 + i * 4 + 3] = (unsigned char)((v >> 24) & 0xFFu);
	}
	LM_HDR_CopyWordsLE (raw + 1, words, 16);
	for (i = 0; i < 16; i++)
	{
		uint32_t expect = 0x10203040u + (uint32_t)i * 0x01030507u;
		CHECK (words[i] == expect, "unaligned copy %d: got 0x%08x want 0x%08x", i, words[i], expect);
	}
	free (raw);
	free (words);

	/* 2000 random HDR triples round-trip through both RGB9_E5 and RGBA16F */
	for (i = 0; i < 2000; i++)
	{
		float scale = powf (2.0f, -12.0f + rng_float01 () * 24.0f);
		float r = rng_float01 () * scale;
		float g = rng_float01 () * scale;
		float b = rng_float01 () * scale;
		float maxc = r > g ? r : g;
		float out[3], tol;
		uint32_t w;
		uint16_t h4[4];

		if (b > maxc) maxc = b;
		w = LM_HDR_PackE5BGR9 (r, g, b);
		LM_HDR_UnpackE5BGR9 (w, out);
		tol = maxc * (1.0f / 256.0f) + 1e-6f;
		CHECK (fabsf (out[0] - r) <= tol &&
		       fabsf (out[1] - g) <= tol &&
		       fabsf (out[2] - b) <= tol,
		       "RGB9_E5 fuzz %d: in (%g %g %g) out (%g %g %g) tol %g",
		       i, r, g, b, out[0], out[1], out[2], tol);

		LM_HDR_PackRGBA16F (h4, r, g, b, 1.0f);
		CHECK (fabsf (LM_HDR_HalfToFloat (h4[0]) - r) <= r * 0.002f + 1e-6f &&
		       fabsf (LM_HDR_HalfToFloat (h4[1]) - g) <= g * 0.002f + 1e-6f &&
		       fabsf (LM_HDR_HalfToFloat (h4[2]) - b) <= b * 0.002f + 1e-6f &&
		       LM_HDR_HalfToFloat (h4[3]) == 1.0f,
		       "RGBA16F fuzz %d", i);
	}

	/* 2000 arbitrary 32-bit E5BGR9 words never produce NaN/Inf/negative */
	for (i = 0; i < 2000; i++)
	{
		uint32_t w = rng_u32 ();
		float out[3], rt[3];
		uint32_t w2;

		LM_HDR_UnpackE5BGR9 (w, out);
		CHECK (isfinite (out[0]) && isfinite (out[1]) && isfinite (out[2]) &&
		       out[0] >= 0.0f && out[1] >= 0.0f && out[2] >= 0.0f &&
		       out[0] <= LM_HDR_E5BGR9_MAX && out[1] <= LM_HDR_E5BGR9_MAX && out[2] <= LM_HDR_E5BGR9_MAX,
		       "fuzz word 0x%08x invalid decode", w);
		w2 = LM_HDR_PackE5BGR9 (out[0], out[1], out[2]);
		LM_HDR_UnpackE5BGR9 (w2, rt);
		CHECK (fabsf (rt[0] - out[0]) <= out[0] * 1e-5f + 1e-7f &&
		       fabsf (rt[1] - out[1]) <= out[1] * 1e-5f + 1e-7f &&
		       fabsf (rt[2] - out[2]) <= out[2] * 1e-5f + 1e-7f,
		       "fuzz word 0x%08x round-trip mismatch", w);
	}
}

int main (void)
{
	test_format_parsing ();
	test_e5bgr9_vectors ();
	test_half_float ();
	test_fuzz_and_bounds ();

	if (!fails)
		printf ("ok\n");
	return fails != 0;
}
