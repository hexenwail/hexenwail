/*
 * rg_readpixels_float_test.c -- unit tests for engine/h2shared/rg_half_float.h (#77).
 *
 * Exhaustively verifies IEEE-754 binary16 -> float32 decoding across all
 * 65,536 16-bit patterns (+-0, normals, subnormals, +-Inf, qNaN/sNaN,
 * negative values) and RG_UnpackRGBA16FToFloat (lane ordering, unaligned
 * source, zero-pixel no-op, mixed special values).
 */

#ifndef USE_SDL_GPU
#error rg_readpixels_float_test.c exercises SDL_GPU backend headers; compile with -DUSE_SDL_GPU
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rg_half_float.h"

static int failures;

static void check (int cond, const char *msg)
{
	if (!cond)
	{
		fprintf (stderr, "FAIL: %s\n", msg);
		failures++;
	}
}

static uint32_t float_bits (float f)
{
	uint32_t b;
	memcpy (&b, &f, sizeof(b));
	return b;
}

static void test_special_values (void)
{
	float v;

	/* +-0.0 exact bit pattern */
	check (float_bits (RG_HalfToFloat (0x0000u)) == 0x00000000u, "+0.0 exact bits");
	check (float_bits (RG_HalfToFloat (0x8000u)) == 0x80000000u, "-0.0 exact bits");

	/* Canonical normals */
	check (RG_HalfToFloat (0x3C00u) == 1.0f, "1.0");
	check (RG_HalfToFloat (0xBC00u) == -1.0f, "-1.0");
	check (RG_HalfToFloat (0x3800u) == 0.5f, "0.5");
	check (RG_HalfToFloat (0xB800u) == -0.5f, "-0.5");
	check (RG_HalfToFloat (0x3E00u) == 1.5f, "1.5");
	check (RG_HalfToFloat (0xBE00u) == -1.5f, "-1.5");
	check (RG_HalfToFloat (0x4000u) == 2.0f, "2.0");
	check (RG_HalfToFloat (0xC000u) == -2.0f, "-2.0");
	check (RG_HalfToFloat (0x0400u) == ldexpf (1.0f, -14), "min positive normal 2^-14");
	check (RG_HalfToFloat (0x8400u) == -ldexpf (1.0f, -14), "min negative normal -2^-14");
	check (RG_HalfToFloat (0x7BFFu) == 65504.0f, "max finite +65504.0");
	check (RG_HalfToFloat (0xFBFFu) == -65504.0f, "max finite -65504.0");

	/* Boundary subnormals */
	check (RG_HalfToFloat (0x0001u) == ldexpf (1.0f, -24), "min positive subnormal 2^-24");
	check (RG_HalfToFloat (0x8001u) == -ldexpf (1.0f, -24), "min negative subnormal -2^-24");
	check (RG_HalfToFloat (0x0200u) == ldexpf (1.0f, -15), "mid subnormal 2^-15");
	check (RG_HalfToFloat (0x03FFu) == ldexpf (1023.0f, -24), "max positive subnormal 1023*2^-24");
	check (RG_HalfToFloat (0x83FFu) == -ldexpf (1023.0f, -24), "max negative subnormal -1023*2^-24");

	/* +-Inf */
	v = RG_HalfToFloat (0x7C00u);
	check (isinf (v) && !signbit (v) && float_bits (v) == 0x7F800000u, "+Inf exact bits");
	v = RG_HalfToFloat (0xFC00u);
	check (isinf (v) && signbit (v) && float_bits (v) == 0xFF800000u, "-Inf exact bits");

	/* Quiet and signaling NaNs */
	v = RG_HalfToFloat (0x7E00u);
	check (isnan (v) && !signbit (v) && (float_bits (v) & 0x00400000u) != 0u, "+qNaN");
	v = RG_HalfToFloat (0x7C01u);
	check (isnan (v) && !signbit (v) && (float_bits (v) & 0x00400000u) != 0u, "+sNaN quieted");
	v = RG_HalfToFloat (0xFE00u);
	check (isnan (v) && signbit (v) && (float_bits (v) & 0x00400000u) != 0u, "-qNaN");
	v = RG_HalfToFloat (0xFC01u);
	check (isnan (v) && signbit (v) && (float_bits (v) & 0x00400000u) != 0u, "-sNaN quieted");
}

static void test_exhaustive_65536 (void)
{
	uint32_t h;

	for (h = 0; h < 65536u; h++)
	{
		uint32_t sign = (h >> 15) & 1u;
		uint32_t exp = (h >> 10) & 0x1Fu;
		uint32_t mant = h & 0x03FFu;
		float got = RG_HalfToFloat ((uint16_t) h);
		uint32_t gbits = float_bits (got);

		if (exp == 0u && mant == 0u)
		{
			uint32_t want_bits = sign ? 0x80000000u : 0x00000000u;
			if (gbits != want_bits)
			{
				fprintf (stderr, "FAIL: zero 0x%04x -> 0x%08x, want 0x%08x\n",
					 h, gbits, want_bits);
				failures++;
				return;
			}
		}
		else if (exp == 0u)
		{
			float want = ldexpf ((float) mant, -24);
			if (sign)
				want = -want;
			if (gbits != float_bits (want))
			{
				fprintf (stderr, "FAIL: subnormal 0x%04x -> %g (0x%08x), want %g (0x%08x)\n",
					 h, (double) got, gbits, (double) want, float_bits (want));
				failures++;
				return;
			}
		}
		else if (exp == 31u && mant == 0u)
		{
			uint32_t want_bits = sign ? 0xFF800000u : 0x7F800000u;
			if (gbits != want_bits)
			{
				fprintf (stderr, "FAIL: inf 0x%04x -> 0x%08x, want 0x%08x\n",
					 h, gbits, want_bits);
				failures++;
				return;
			}
		}
		else if (exp == 31u)
		{
			if (!isnan (got) || ((gbits >> 31) != sign) || ((gbits & 0x00400000u) == 0u))
			{
				fprintf (stderr, "FAIL: nan 0x%04x -> 0x%08x\n", h, gbits);
				failures++;
				return;
			}
		}
		else
		{
			float want = ldexpf ((float) (1024u + mant), (int) exp - 25);
			if (sign)
				want = -want;
			if (gbits != float_bits (want))
			{
				fprintf (stderr, "FAIL: normal 0x%04x -> %g (0x%08x), want %g (0x%08x)\n",
					 h, (double) got, gbits, (double) want, float_bits (want));
				failures++;
				return;
			}
		}
	}
}

static void test_unpack_rgba16f (void)
{
	/* Intentionally unaligned input (offset +1) with 3 pixels mixing all classes. */
	uint8_t raw[1 + 3 * 8];
	uint16_t src_h[12] = {
		0x3C00u, 0xBE00u, 0x0001u, 0x8000u,	/* (1.0, -1.5, 2^-24, -0.0) */
		0x7BFFu, 0xFBFFu, 0x03FFu, 0x0000u,	/* (65504, -65504, 1023*2^-24, +0.0) */
		0x7C00u, 0xFC00u, 0x7E00u, 0xC200u,	/* (+Inf, -Inf, qNaN, -3.0) */
	};
	float out[12];
	float canary[4] = { 11.0f, 22.0f, 33.0f, 44.0f };

	/* Zero pixels must leave destination untouched */
	RG_UnpackRGBA16FToFloat (raw + 1, canary, 0);
	check (canary[0] == 11.0f && canary[1] == 22.0f && canary[2] == 33.0f && canary[3] == 44.0f,
	       "unpack 0 pixels leaves destination untouched");

	memset (raw, 0xCC, sizeof(raw));
	memcpy (raw + 1, src_h, sizeof(src_h));
	memset (out, 0, sizeof(out));
	RG_UnpackRGBA16FToFloat (raw + 1, out, 3);

	check (out[0] == 1.0f, "px0.r == 1.0");
	check (out[1] == -1.5f, "px0.g == -1.5");
	check (out[2] == ldexpf (1.0f, -24), "px0.b == 2^-24");
	check (float_bits (out[3]) == 0x80000000u, "px0.a == -0.0");

	check (out[4] == 65504.0f, "px1.r == 65504.0");
	check (out[5] == -65504.0f, "px1.g == -65504.0");
	check (out[6] == ldexpf (1023.0f, -24), "px1.b == max subnormal");
	check (float_bits (out[7]) == 0x00000000u, "px1.a == +0.0");

	check (isinf (out[8]) && !signbit (out[8]), "px2.r == +Inf");
	check (isinf (out[9]) && signbit (out[9]), "px2.g == -Inf");
	check (isnan (out[10]), "px2.b == NaN");
	check (out[11] == -3.0f, "px2.a == -3.0");
}

int main (void)
{
	test_special_values ();
	test_exhaustive_65536 ();
	test_unpack_rgba16f ();

	if (failures)
	{
		fprintf (stderr, "rg_readpixels_float_test: %d failure(s)\n", failures);
		return 1;
	}
	printf ("rg_readpixels_float_test: all 65536 binary16 patterns and RGBA16F unpack checks passed\n");
	return 0;
}
