/* bspx.c -- the BSPX lump directory that follows a BSP's own lumps
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * GitHub #1304 (L4).  The reader follows FTEQW's BSPX_Setup and
 * BSPX_FindLump (engine/common/q1bsp.c): the directory sits at the first
 * 4-aligned offset past every standard lump, a bad directory is ignored as a
 * whole, and the first lump of a name wins.  Ironwail reads no BSPX at all.
 *
 * Where it is stricter than FTEQW: FTEQW tests each entry's
 * fileofs + filelen against the file as a 32-bit unsigned sum, so an offset
 * near 4 GiB plus a small length wraps under the file size and passes; and it
 * swaps the directory in place.  Here no sum is formed that could wrap (each
 * test subtracts from the file size instead, in 64 bits), and the file is
 * never written.
 */

#include <string.h>
#include "bspx.h"

unsigned int BSPX_ReadU32 (const unsigned char *p)
{
	return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
		((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

unsigned short BSPX_ReadU16 (const unsigned char *p)
{
	return (unsigned short)(p[0] | (p[1] << 8));
}

float BSPX_ReadFloat (const unsigned char *p)
{
	unsigned int	u = BSPX_ReadU32 (p);
	float		f;

	memcpy (&f, &u, sizeof(f));
	return f;
}

bspx_status_t BSPX_Setup (bspx_t *bx, const void *base, long filesize,
			  const int *lumps, int numlumps)
{
	const unsigned char	*file = (const unsigned char *) base;
	/* long long, not long: long is 32 bits on win64, where a uint32 offset
	 * of 2^31 or more would turn negative and slip under every test. */
	long long	end, count, size = filesize;
	int		i;

	bx->base = file;
	bx->filesize = filesize;
	bx->dir = NULL;
	bx->numlumps = 0;

	if (!file || filesize <= 0 || numlumps < 0)
		return BSPX_NONE;

	/* The standard header itself: the version, then the lump table. */
	end = 4 + 8L * numlumps;
	for (i = 0; i < numlumps; i++)
	{
		long long	ofs = lumps[2 * i], len = lumps[2 * i + 1];

		/* An empty lump says nothing about where the data ends: some
		 * compilers leave its offset anywhere, even past the file. */
		if (len <= 0)
			continue;
		if (ofs < 0 || ofs > size || len > size - ofs)
			return BSPX_NONE;	/* the caller's own check owns this */
		if (ofs + len > end)
			end = ofs + len;
	}
	end = (end + 3) & ~3LL;

	if (end > size || size - end < 8)
		return BSPX_NONE;
	if (memcmp (file + end, "BSPX", 4))
		return BSPX_NONE;

	count = BSPX_ReadU32 (file + end + 4);
	if (count > (size - end - 8) / BSPX_ENTRYSIZE)
		return BSPX_BAD;

	for (i = 0; i < count; i++)
	{
		const unsigned char	*e = file + end + 8 + (long long) i * BSPX_ENTRYSIZE;
		long long	ofs = BSPX_ReadU32 (e + BSPX_NAMELEN);
		long long	len = BSPX_ReadU32 (e + BSPX_NAMELEN + 4);

		/* FTEQW drops the whole directory for one bad entry: a lump that
		 * runs off the end means the file was truncated, and then
		 * nothing in the directory can be trusted. */
		if (ofs > size || len > size - ofs)
			return BSPX_BAD;
	}

	bx->dir = file + end + 8;
	bx->numlumps = (int) count;
	return BSPX_OK;
}

const unsigned char *BSPX_FindLump (const bspx_t *bx, const char *name, long *size)
{
	int	i;

	*size = 0;
	if (!bx || !bx->dir)
		return NULL;

	for (i = 0; i < bx->numlumps; i++)
	{
		const unsigned char	*e = bx->dir + (long long) i * BSPX_ENTRYSIZE;

		if (strncmp ((const char *) e, name, BSPX_NAMELEN))
			continue;
		*size = (long) BSPX_ReadU32 (e + BSPX_NAMELEN + 4);
		if (!*size)
			return NULL;
		return bx->base + BSPX_ReadU32 (e + BSPX_NAMELEN);
	}
	return NULL;
}

long BSPX_RGBLighting (const bspx_t *bx, long monolen, const unsigned char **rgb)
{
	long	size;
	const unsigned char	*p = BSPX_FindLump (bx, "RGBLIGHTING", &size);

	*rgb = NULL;
	if (!p)
		return 0;
	if (monolen > 0 ? size != monolen * 3 : size % 3)
		return -1;
	*rgb = p;
	return size / 3;
}

long BSPX_PackedLighting (const bspx_t *bx, long monolen, const unsigned char **packed)
{
	long	size;
	const unsigned char *p = BSPX_FindLump (bx, "LIGHTING_E5BGR9", &size);

	*packed = NULL;
	if (!p)
		return 0;
	if (size % 4 || (monolen > 0 && size / 4 != monolen))
		return -1;
	*packed = p;
	return size / 4;
}

/* RGB9E5 stores mantissa * 2^(exponent - 24). As in FTE's r_surf.c,
 * 1.0 is byte 128. Round to nearest and saturate at the byte boundary. */
static unsigned char BSPX_LightByte (unsigned int m, unsigned int exponent)
{
	unsigned int v;

	if (exponent < 17)
		v = (m + (1u << (16 - exponent))) >> (17 - exponent);
	else
		v = m << (exponent - 17);
	return v > 255 ? 255 : (unsigned char)v;
}

void BSPX_UnpackLighting (const unsigned char *packed, unsigned char *out, long count, int mono)
{
	for (; count > 0; count--, packed += 4)
	{
		unsigned int word = BSPX_ReadU32 (packed), exponent = word >> 27;
		unsigned int r = word & 511, g = (word >> 9) & 511, b = (word >> 18) & 511;

		if (mono)
		{
			unsigned int maxrg = r > g ? r : g;
			*out++ = BSPX_LightByte (maxrg > b ? maxrg : b, exponent);
		}
		else
		{
			*out++ = BSPX_LightByte (r, exponent);
			*out++ = BSPX_LightByte (g, exponent);
			*out++ = BSPX_LightByte (b, exponent);
		}
	}
}

void BSPX_RGBToMono (const unsigned char *rgb, unsigned char *mono, long numsamples)
{
	long	i;

	for (i = 0; i < numsamples; i++, rgb += 3)
	{
		unsigned char	m = rgb[0];

		if (rgb[1] > m)
			m = rgb[1];
		if (rgb[2] > m)
			m = rgb[2];
		mono[i] = m;
	}
}

/* A lump of exactly count * each bytes, or NULL; *bad says it was there but
 * the wrong size.  count * each is formed in 64 bits: a BSP2 face count times
 * 40 passes 2^31. */
static const unsigned char *BSPX_SizedLump (const bspx_t *bx, const char *name,
					    long long count, long long each, int *bad)
{
	long			size;
	const unsigned char	*p = BSPX_FindLump (bx, name, &size);

	*bad = 0;
	if (!p)
		return NULL;
	if (count <= 0 || (long long)size != count * each)
	{
		*bad = 1;
		return NULL;
	}
	return p;
}

/* The styles lumps hold a whole number of styles a face, at least one. */
static const unsigned char *BSPX_StylesLump (const bspx_t *bx, const char *name, long long count,
					     int bytes, int *perface, int *bad)
{
	long			size;
	const unsigned char	*p = BSPX_FindLump (bx, name, &size);

	*bad = 0;
	if (!p)
		return NULL;
	if (count <= 0 || size % (count * bytes) || size / (count * bytes) > 255)
	{
		*bad = 1;
		return NULL;
	}
	*perface = (int)(size / (count * bytes));
	return p;
}

int BSPX_LightmapLumps (const bspx_t *bx, long numfaces, bspx_lmlumps_t *lm)
{
	int	mask = 0, bad, perface = 0;

	memset (lm, 0, sizeof(*lm));
	lm->offsets = BSPX_SizedLump (bx, "LMOFFSET", numfaces, 4, &bad);
	if (bad)
		mask |= BSPX_BAD_LMOFFSET;
	lm->styles = BSPX_StylesLump (bx, "LMSTYLE16", numfaces, 2, &perface, &bad);
	if (bad)
		mask |= BSPX_BAD_LMSTYLE;
	if (lm->styles)
		lm->stylebytes = 2;
	else
	{
		lm->styles = BSPX_StylesLump (bx, "LMSTYLE", numfaces, 1, &perface, &bad);
		if (bad)
			mask |= BSPX_BAD_LMSTYLE;
		if (lm->styles)
			lm->stylebytes = 1;
	}
	lm->stylesperface = lm->styles ? perface : 0;
	lm->shifts = BSPX_SizedLump (bx, "LMSHIFT", numfaces, 1, &bad);
	if (bad)
	{
		mask |= BSPX_BAD_LMSHIFT;
		lm->offsets = NULL;
		lm->styles = NULL;
		lm->stylebytes = lm->stylesperface = 0;
	}
	lm->decoupled = BSPX_SizedLump (bx, "DECOUPLED_LM", numfaces, BSPX_DECOUPLED_SIZE, &bad);
	if (bad)
		mask |= BSPX_BAD_DECOUPLED;
	return mask;
}

void BSPX_FaceLightmap (const bspx_lmlumps_t *lm, long face, int lightofs, bspx_facelm_t *out)
{
	int	i, j;

	memset (out, 0, sizeof(*out));
	out->shift = 4;
	out->lightofs = lightofs;

	if (lm->decoupled)
	{
		const unsigned char	*d = lm->decoupled + (long long)face * BSPX_DECOUPLED_SIZE;
		unsigned int		ofs = BSPX_ReadU32 (d + 4);

		out->shift = BSPX_LM_DECOUPLED;
		out->size[0] = BSPX_ReadU16 (d);
		out->size[1] = BSPX_ReadU16 (d + 2);
		out->lightofs = ofs == 0xffffffffu ? -1 : (long long)ofs;
		for (i = 0; i < 2; i++)
			for (j = 0; j < 4; j++)
				out->vecs[i][j] = BSPX_ReadFloat (d + 8 + (i * 4 + j) * 4);
	}
	else
	{
		if (lm->shifts)
			out->shift = lm->shifts[face];
		if (lm->offsets)
			out->lightofs = (int)BSPX_ReadU32 (lm->offsets + (long long)face * 4);
	}

	if (lm->styles)
	{
		const unsigned char	*p = lm->styles +
			(long long)face * lm->stylesperface * lm->stylebytes;
		int			ended = 0;

		out->hasstyles = 1;
		for (i = 0; i < 4; i++)
		{
			unsigned int	st = 255;

			if (!ended && i < lm->stylesperface)
				st = lm->stylebytes == 2 ? BSPX_ReadU16 (p + i * 2) : p[i];
			if (st >= 255)
			{
				st = 255;
				ended = 1;
			}
			out->styles[i] = (unsigned char)st;
		}
	}
}

static int BSPX_MonoFits (long long offset, long long area, const unsigned char *styles, long samples)
{
	int maps;

	for (maps = 0; maps < 4 && styles[maps] != 255; maps++)
		;
	return maps && offset >= 0 && offset < samples && area * maps <= samples - offset;
}

unsigned char *BSPX_MonoSamples (const bspx_lmlumps_t *lm, long face, int lightofs,
				unsigned char styles[4], const int extents[2],
				unsigned char *data, long samples)
{
	long long area;

	if (!data || extents[0] < 0 || extents[1] < 0)
		return NULL;
	area = (extents[0] / 16 + 1LL) * (extents[1] / 16 + 1LL);
	/* Never pair a replacement style list with the original samples on
	 * fallback. Decoupled lightmaps also have their own texture axes. */
	if (!lm->decoupled && (lm->offsets || lm->styles) &&
	    (!lm->shifts || lm->shifts[face] == 4))
	{
		bspx_facelm_t f;

		BSPX_FaceLightmap (lm, face, lightofs, &f);
		if (f.lightofs == -1)
			return NULL;
		if (BSPX_MonoFits (f.lightofs, area, f.hasstyles ? f.styles : styles, samples))
		{
			if (f.hasstyles)
				memcpy (styles, f.styles, sizeof(f.styles));
			return data + f.lightofs;
		}
	}
	return BSPX_MonoFits (lightofs, area, styles, samples) ? data + lightofs : NULL;
}
