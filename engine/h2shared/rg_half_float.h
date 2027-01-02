/* rg_half_float.h -- IEEE-754 binary16 -> float32 decode for SDL_GPU readback (#77)
 *
 * Pure conversion helpers used by rg_target.c (RG_ReadPixels) when reading
 * back an R16G16B16A16_FLOAT render target as GL_RGBA / GL_FLOAT.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef RG_HALF_FLOAT_H
#define RG_HALF_FLOAT_H

#ifndef USE_SDL_GPU
#error rg_half_float.h belongs to the SDL_GPU backend; include it only under USE_SDL_GPU
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Decode an IEEE-754 binary16 value to IEEE-754 binary32 float.
 * Preserves sign of +-0.0, exact normal and subnormal values, +-Inf, and
 * quiet NaN payload + sign. */
static inline float RG_HalfToFloat (uint16_t h)
{
	uint32_t	sign = ((uint32_t)(h & 0x8000u)) << 16;
	uint32_t	exp = (uint32_t)((h >> 10) & 0x1Fu);
	uint32_t	mant = (uint32_t)(h & 0x03FFu);
	uint32_t	bits;
	float		out;

	if (exp == 0u)
	{
		if (mant == 0u)
		{
			bits = sign;
		}
		else
		{
			/* Subnormal: (-1)^sign * mant * 2^-24. */
			uint32_t	e = 113u;	/* 127 - 14 */

			while ((mant & 0x0400u) == 0u)
			{
				mant <<= 1;
				e--;
			}
			mant &= 0x03FFu;
			bits = sign | (e << 23) | (mant << 13);
		}
	}
	else if (exp == 31u)
	{
		if (mant == 0u)
			bits = sign | 0x7F800000u;			/* +-Inf */
		else
			bits = sign | 0x7FC00000u | (mant << 13);	/* qNaN */
	}
	else
	{
		bits = sign | ((exp + 112u) << 23) | (mant << 13);
	}

	memcpy (&out, &bits, sizeof(out));
	return out;
}

/* Unpack `npixels` tightly packed RGBA16F texels (8 bytes/pixel) into `dst`
 * as RGBA32F (16 bytes/pixel, 4 floats/pixel).  `src` and `dst` must not
 * overlap; `src` need not be aligned. */
static inline void RG_UnpackRGBA16FToFloat (const void *src, float *dst, size_t npixels)
{
	const uint8_t	*in = (const uint8_t *) src;
	float		*out = dst;
	size_t		i;

	for (i = 0; i < npixels; i++, in += 8, out += 4)
	{
		uint16_t	h[4];

		memcpy (h, in, sizeof(h));
		out[0] = RG_HalfToFloat (h[0]);
		out[1] = RG_HalfToFloat (h[1]);
		out[2] = RG_HalfToFloat (h[2]);
		out[3] = RG_HalfToFloat (h[3]);
	}
}

#endif /* RG_HALF_FLOAT_H */
