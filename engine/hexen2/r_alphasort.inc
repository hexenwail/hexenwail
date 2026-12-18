/* Translucent entity ordering for both renderers.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
typedef struct sortedent_s {
	entity_t	*ent;
	vec_t		len;
} sortedent_t;

/*
 * R_AlphaSortRadix
 *
 * LSD radix sort over the 4 bytes of the IEEE 754 bit pattern of `len`.
 * `len` is a squared distance (always >= 0), so the unsigned bit pattern
 * compares in the same order as the float value.  Inverting the bits
 * makes the natural ascending sort yield descending output (back-to-
 * front) without an extra reverse pass.  Stable, O(n), matches Ironwail.
 */
static void R_AlphaSortRadix (sortedent_t *ents, int n)
{
	static sortedent_t	tmp[MAX_VISEDICTS];
	uint32_t		hist[4][256];
	int			i, b;
	sortedent_t		*src, *dst, *swap;

	if (n < 2)
		return;

	memset (hist, 0, sizeof (hist));
	for (i = 0; i < n; i++)
	{
		vec3_t delta;
		uint32_t bits;
		VectorSubtract (ents[i].ent->origin, r_origin, delta);
		ents[i].len = DotProduct (delta, delta);
		memcpy (&bits, &ents[i].len, 4);
		bits = ~bits;
		hist[0][(bits      ) & 0xFF]++;
		hist[1][(bits >>  8) & 0xFF]++;
		hist[2][(bits >> 16) & 0xFF]++;
		hist[3][(bits >> 24) & 0xFF]++;
	}

	for (b = 0; b < 4; b++)
	{
		uint32_t s = 0;
		for (i = 0; i < 256; i++)
		{
			uint32_t c = hist[b][i];
			hist[b][i] = s;
			s += c;
		}
	}

	src = ents;
	dst = tmp;
	for (b = 0; b < 4; b++)
	{
		for (i = 0; i < n; i++)
		{
			uint32_t bits;
			memcpy (&bits, &src[i].len, 4);
			bits = ~bits;
			dst[hist[b][(bits >> (b * 8)) & 0xFF]++] = src[i];
		}
		swap = src; src = dst; dst = swap;
	}
	/* 4 swaps -> src is back at `ents`, which holds the final result. */
}
