/* Translucent entity ordering for both renderers.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
typedef struct sortedent_s {
	entity_t	*ent;
	vec_t		len;
} sortedent_t;

static uint32_t R_AlphaDistanceKey (sortedent_t *entry)
{
	vec3_t delta;
	uint32_t bits;
	VectorSubtract (entry->ent->origin, r_origin, delta);
	entry->len = DotProduct (delta, delta);
	memcpy (&bits, &entry->len, sizeof (bits));
	return ~bits;
}

static inline void R_AlphaCountKey (uint32_t hist[4][256], uint32_t key)
{
	hist[0][key & 0xFF]++;
	hist[1][(key >> 8) & 0xFF]++;
	hist[2][(key >> 16) & 0xFF]++;
	hist[3][key >> 24]++;
}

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
	enum { INSERTION_LIMIT = 32 };
	uint32_t		lastkey = 0;
	int			i, b;
	sortedent_t		*src, *dst, *swap;

	if (n < 2)
		return;

	/* For short lists, shifting a few entries costs less than clearing
	 * and prefix-summing 1024 histogram bins. Keep equal keys stable. */
	if (n <= INSERTION_LIMIT)
	{
		uint32_t keys[INSERTION_LIMIT];
		for (i = 0; i < n; i++)
		{
			uint32_t key = R_AlphaDistanceKey (&ents[i]);
			sortedent_t entry = ents[i];
			int j = i;
			while (j > 0 && keys[j-1] > key)
			{
				keys[j] = keys[j-1];
				ents[j] = ents[j-1];
				j--;
			}
			keys[j] = key;
			ents[j] = entry;
		}
		return;
	}

	/* Already back-to-front (including ties): avoid touching the
	 * histogram at all. Stop at the first inversion, leaving the
	 * computed distances in place for the radix pass. */
	for (i = 0; i < n; i++)
	{
		uint32_t key = R_AlphaDistanceKey (&ents[i]);
		if (key < lastkey)
			break;
		lastkey = key;
	}
	if (i == n)
		return;

	memset (hist, 0, sizeof (hist));
	for (b = 0; b <= i; b++)
	{
		uint32_t bits;
		memcpy (&bits, &ents[b].len, sizeof (bits));
		lastkey = ~bits;
		R_AlphaCountKey (hist, lastkey);
	}
	for (i++; i < n; i++)
	{
		lastkey = R_AlphaDistanceKey (&ents[i]);
		R_AlphaCountKey (hist, lastkey);
	}

	src = ents;
	dst = tmp;
	for (b = 0; b < 4; b++)
	{
		uint32_t s = 0;
		/* If every key shares the last key's byte, this stable pass
		 * cannot change the order. Leave the buffers in place. */
		if (hist[b][(lastkey >> (b * 8)) & 0xFF] == (uint32_t)n)
			continue;
		for (i = 0; i < 256; i++)
		{
			uint32_t c = hist[b][i];
			hist[b][i] = s;
			s += c;
		}
		for (i = 0; i < n; i++)
		{
			uint32_t bits;
			memcpy (&bits, &src[i].len, 4);
			bits = ~bits;
			dst[hist[b][(bits >> (b * 8)) & 0xFF]++] = src[i];
		}
		swap = src; src = dst; dst = swap;
	}
	if (src != ents)
		memcpy (ents, src, n * sizeof (*ents));
}
