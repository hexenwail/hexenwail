/*
 * soft_colormap.h -- shared colormap fullbright-start parsing and software
 * renderer colormap builder for live gl_fullbrights parity (GitHub #12).
 *
 * Pure C99 with no engine-header dependencies so both engine builds
 * (gl_vidsdl.c, vid_soft_web.c, r_soft_web.c) and standalone unit tests
 * (engine/tests/soft_fullbrights_test.c) share one implementation.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef HX2_SOFT_COLORMAP_H
#define HX2_SOFT_COLORMAP_H

#include <stddef.h>
#include <string.h>

#define CM_GRADES	64
#define CM_COLORS	256
#define CM_TABLE_SIZE	(CM_GRADES * CM_COLORS)

/*
 * Parse the trailing fullbright-count byte at offset 64 * 256 in
 * gfx/colormap.lmp.  Returns the first fullbright palette index in 1..255,
 * defaulting to 255 (Hexen II: only transparent index 255) when the colormap
 * is NULL, truncated, or carries an out-of-range count (e.g. 0).
 *
 * Reading a single byte guarded by size avoids both the 4-byte past-the-end
 * read (uhexen2-me41) and the stale Quake 32-grade offset bug in WEBSOFT
 * (vid_soft_web.c reading offset 32 * 256 in the middle of the 64-grade map).
 */
static inline int CM_FullbrightStart (const unsigned char *colormap, long size)
{
	int	fbcount;

	if (!colormap || size <= (long)CM_TABLE_SIZE)
		return 255;

	fbcount = (int)colormap[CM_TABLE_SIZE];
	if (fbcount >= 1 && fbcount <= 255)
		return 256 - fbcount;

	return 255;
}

/*
 * Nearest opaque palette entry (indices 0..254) in squared RGB distance.
 * Index 255 is Hexen II's transparency key (TRANSPARENT_COLOR) and is never
 * emitted as a shaded texel.
 */
static inline unsigned char CM_NearestPaletteIndex (
	const unsigned char *palette, int r, int g, int b)
{
	int	i;
	int	best_idx = 0;
	int	best_dist = 0x7fffffff;

	for (i = 0; i < 255; i++)
	{
		int	dr = r - (int)palette[i * 3 + 0];
		int	dg = g - (int)palette[i * 3 + 1];
		int	db = b - (int)palette[i * 3 + 2];
		int	dist = dr * dr + dg * dg + db * db;

		if (dist < best_dist)
		{
			best_dist = dist;
			best_idx = i;
			if (dist == 0)
				break;
		}
	}

	return (unsigned char)best_idx;
}

/*
 * Build the 64x256 software lighting table into dst from src (host_colormap).
 *
 * - When enable_fullbrights != 0: copies src verbatim (bit-for-bit identical
 *   to the classic WEBSOFT default).
 * - When enable_fullbrights == 0: preserves indices < fullbright_start and
 *   transparent index 255 verbatim from src across all 64 grades, and shades
 *   indices fullbright_start..254 across the 64 lighting grades (grade 0
 *   brightest / ~2x overbright, grade 31 identity 1x, grade 63 black) via
 *   nearest-RGB palette match in 0..254.
 */
static inline void CM_BuildSoftwareColormap (
	unsigned char *dst,
	const unsigned char *src,
	const unsigned char *palette,
	int fullbright_start,
	int enable_fullbrights)
{
	int	grade, idx;

	if (!dst || !src)
		return;

	if (dst != src)
		memcpy (dst, src, CM_TABLE_SIZE);

	if (enable_fullbrights || !palette)
		return;

	if (fullbright_start < 0)
		fullbright_start = 0;
	if (fullbright_start >= 255)
		return;

	for (grade = 0; grade < CM_GRADES; grade++)
	{
		int	scale_num = (CM_GRADES - 1) - grade;
		unsigned char	*row = dst + grade * CM_COLORS;

		for (idx = fullbright_start; idx < 255; idx++)
		{
			int	r = ((int)palette[idx * 3 + 0] * scale_num + 16) / 32;
			int	g = ((int)palette[idx * 3 + 1] * scale_num + 16) / 32;
			int	b = ((int)palette[idx * 3 + 2] * scale_num + 16) / 32;

			if (r > 255) r = 255;
			if (g > 255) g = 255;
			if (b > 255) b = 255;

			row[idx] = CM_NearestPaletteIndex (palette, r, g, b);
		}
	}
}

#ifdef WEBSOFT
void VID_RebuildColormap (void);
#endif

#endif	/* HX2_SOFT_COLORMAP_H */
