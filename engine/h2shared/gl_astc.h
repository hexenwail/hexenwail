/*
 * gl_astc.h -- KHR_texture_compression_astc_ldr format metadata (#1304 T1).
 *
 * Pure C99 definitions for the 14 standard 2D ASTC LDR block footprints in
 * both linear RGBA and sRGB8_ALPHA8 encodings (28 GL internal formats).
 * Every ASTC block is 128 bits (16 bytes), while the texel footprint varies
 * from 4x4 up to 12x12 -- unlike S3TC/RGTC/BPTC, mip byte sizes cannot
 * hardcode 4x4 blocks.
 *
 * Spelled out here rather than taken from system GL headers so Desktop GL,
 * OpenGL ES 3.0, WebGL2, and standalone unit tests all agree.
 *
 * Copyright (C) 2026 uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef GL_ASTC_H
#define GL_ASTC_H

#include <stddef.h>

#define ASTC_BLOCK_BYTES	16

/* Linear RGBA ASTC LDR 2D formats (GL_KHR_texture_compression_astc_ldr) */
#ifndef GL_COMPRESSED_RGBA_ASTC_4x4_KHR
#define GL_COMPRESSED_RGBA_ASTC_4x4_KHR			0x93B0
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define GL_COMPRESSED_RGBA_ASTC_5x4_KHR			0x93B1
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_5x5_KHR
#define GL_COMPRESSED_RGBA_ASTC_5x5_KHR			0x93B2
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_6x5_KHR
#define GL_COMPRESSED_RGBA_ASTC_6x5_KHR			0x93B3
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_6x6_KHR
#define GL_COMPRESSED_RGBA_ASTC_6x6_KHR			0x93B4
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_8x5_KHR
#define GL_COMPRESSED_RGBA_ASTC_8x5_KHR			0x93B5
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_8x6_KHR
#define GL_COMPRESSED_RGBA_ASTC_8x6_KHR			0x93B6
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_8x8_KHR
#define GL_COMPRESSED_RGBA_ASTC_8x8_KHR			0x93B7
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_10x5_KHR
#define GL_COMPRESSED_RGBA_ASTC_10x5_KHR		0x93B8
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_10x6_KHR
#define GL_COMPRESSED_RGBA_ASTC_10x6_KHR		0x93B9
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_10x8_KHR
#define GL_COMPRESSED_RGBA_ASTC_10x8_KHR		0x93BA
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_10x10_KHR
#define GL_COMPRESSED_RGBA_ASTC_10x10_KHR		0x93BB
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_12x10_KHR
#define GL_COMPRESSED_RGBA_ASTC_12x10_KHR		0x93BC
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_12x12_KHR
#define GL_COMPRESSED_RGBA_ASTC_12x12_KHR		0x93BD
#endif

/* sRGB8 Alpha8 ASTC LDR 2D formats (GL_KHR_texture_compression_astc_ldr) */
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR		0x93D0
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR		0x93D1
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR		0x93D2
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR		0x93D3
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR		0x93D4
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR		0x93D5
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR		0x93D6
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR		0x93D7
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR	0x93D8
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR	0x93D9
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR	0x93DA
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR	0x93DB
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR	0x93DC
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR
#define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR	0x93DD
#endif

/*
 * Return 1 and write the block texel footprint (bw, bh) when glformat is one
 * of the 28 standard KHR ASTC LDR 2D internal formats; return 0 otherwise
 * without modifying *bw or *bh.
 */
static inline int ASTC_BlockDims (unsigned int glformat, int *bw, int *bh)
{
	int	w, h;

	switch (glformat)
	{
	case GL_COMPRESSED_RGBA_ASTC_4x4_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR:
		w = 4; h = 4; break;
	case GL_COMPRESSED_RGBA_ASTC_5x4_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR:
		w = 5; h = 4; break;
	case GL_COMPRESSED_RGBA_ASTC_5x5_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR:
		w = 5; h = 5; break;
	case GL_COMPRESSED_RGBA_ASTC_6x5_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR:
		w = 6; h = 5; break;
	case GL_COMPRESSED_RGBA_ASTC_6x6_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR:
		w = 6; h = 6; break;
	case GL_COMPRESSED_RGBA_ASTC_8x5_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR:
		w = 8; h = 5; break;
	case GL_COMPRESSED_RGBA_ASTC_8x6_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR:
		w = 8; h = 6; break;
	case GL_COMPRESSED_RGBA_ASTC_8x8_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR:
		w = 8; h = 8; break;
	case GL_COMPRESSED_RGBA_ASTC_10x5_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR:
		w = 10; h = 5; break;
	case GL_COMPRESSED_RGBA_ASTC_10x6_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR:
		w = 10; h = 6; break;
	case GL_COMPRESSED_RGBA_ASTC_10x8_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR:
		w = 10; h = 8; break;
	case GL_COMPRESSED_RGBA_ASTC_10x10_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR:
		w = 10; h = 10; break;
	case GL_COMPRESSED_RGBA_ASTC_12x10_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR:
		w = 12; h = 10; break;
	case GL_COMPRESSED_RGBA_ASTC_12x12_KHR:
	case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR:
		w = 12; h = 12; break;
	default:
		return 0;
	}

	if (bw)
		*bw = w;
	if (bh)
		*bh = h;
	return 1;
}

static inline int ASTC_IsFormat (unsigned int glformat)
{
	return ASTC_BlockDims (glformat, NULL, NULL);
}

/*
 * Payload byte count for one 2D ASTC mip level: ceil(w / bw) * ceil(h / bh) * 16.
 * Returns 0 if glformat is not a supported ASTC format or w/h < 1.
 */
static inline size_t ASTC_MipBytes (unsigned int glformat, int w, int h)
{
	int	bw, bh;
	size_t	cols, rows;

	if (w < 1 || h < 1 || !ASTC_BlockDims (glformat, &bw, &bh))
		return 0;

	cols = (size_t)((w + bw - 1) / bw);
	rows = (size_t)((h + bh - 1) / bh);
	return cols * rows * (size_t)ASTC_BLOCK_BYTES;
}

#endif /* GL_ASTC_H */
