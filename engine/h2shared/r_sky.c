/*
 * r_sky.c
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#include <float.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"


#ifdef WEBSOFT
cvar_t	r_fastsky = {"r_fastsky", "0", CVAR_ARCHIVE};
cvar_t	r_skyalpha = {"r_skyalpha", "0.67", CVAR_ARCHIVE};
cvar_t	r_skyspeed_back = {"r_skyspeed_back", "8", CVAR_ARCHIVE};
cvar_t	r_skyspeed_front = {"r_skyspeed_front", "16", CVAR_ARCHIVE};

fixed16_t	r_skyphase;
byte		r_skyflatcolor;
static float	lastalpha;
static qboolean sky_has_clouds;
static byte	skyblend[256][256];
#else
static int	iskyspeed = 4;
static int	iskyspeed2 = 1;
float		skyspeed, skyspeed2;
float		skytime;
#endif

byte		*r_skysource;

int		r_skymade;

#if !id68k
static int	lastshift = -1;
#endif

// these are global for amiga m68k asm
ASM_LINKAGE_BEGIN
byte	bottomsky[128*131];
byte	bottommask[128*131];
byte	newsky[128*256];
ASM_LINKAGE_END
		// newsky and topsky both pack in here, 128 bytes
		//  of newsky on the left of each scan, 128 bytes
		//  of topsky on the right, because the low-level
		//  drawers need 256-byte scan widths


#ifdef WEBSOFT
/* Match the exact RGB blend or foreground mean, without rounding first.
 * A completely transparent foreground gives black, as in gl_warp.c (#323). */
static byte R_SkyPaletteColor (double r, double g, double b, int count)
{
	int i, best = 0;
	double bestdist = DBL_MAX;

	if (!count)
		count = 1;
	for (i = 0; i < TRANSPARENT_COLOR; i++)
	{
		const byte *rgb = host_basepal + 3 * i;
		double dr = r - count * rgb[0];
		double dg = g - count * rgb[1];
		double db = b - count * rgb[2];
		double dist = dr*dr + dg*dg + db*db;
		if (dist < bestdist)
		{
			best = i;
			bestdist = dist;
			if (!dist)
				break;
		}
	}
	return best;
}

/* Match each pair of palette indices just once across all scroll phases.
 * TRANSPARENT_COLOR is never returned by the palette search. */
static byte R_SkyBlend (byte front, byte back, float alpha)
{
	byte *color = &skyblend[front][back];

	/* A hole over index 255 is a valid cached 255, not a miss. */
	if (*color == TRANSPARENT_COLOR && front)
	{
		const byte *fg = host_basepal + 3 * front;
		const byte *bg = host_basepal + 3 * back;
		*color = R_SkyPaletteColor (bg[0] + alpha * (fg[0] - bg[0]),
					    bg[1] + alpha * (fg[1] - bg[1]),
					    bg[2] + alpha * (fg[2] - bg[2]), 1);
	}
	return *color;
}

/* Check non-finite cvars even under -ffast-math. */
static qboolean R_SkyFinite (float value)
{
	unsigned int bits;
	memcpy (&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) != 0x7f800000u;
}

static int R_SkyPhase (float speed)
{
	/* Wrap in double before conversion; floor keeps reverse motion aligned
	 * at the seam. */
	if (!R_SkyFinite (speed))
		return 0;
	return (int)floor (fmod (realtime * speed, SKYSIZE)) & SKYMASK;
}
#endif

/*
=============
R_InitSky

A sky texture is 256*128, with the left side being a masked overlay
==============
*/
void R_InitSky (texture_t *mt)
{
	int			i, j;
	const byte	*src = (byte *)mt + mt->offsets[0];
#ifdef WEBSOFT
	int r = 0, g = 0, b = 0, count = 0;
#endif

	for (i = 0; i < SKYSIZE; i++, src += 256)
	{
		byte *front = bottomsky + i * 131;
		byte *mask = bottommask + i * 131;

		memcpy (newsky + i * 256 + SKYSIZE, src + SKYSIZE, SKYSIZE);
		for (j = 0; j < SKYSIZE; j++)
		{
			front[j] = src[j];
			mask[j] = src[j] ? 0 : 0xff;
#ifdef WEBSOFT
			if (src[j])
			{
				const byte *rgb = host_basepal + 3 * src[j];
				r += rgb[0];
				g += rgb[1];
				b += rgb[2];
				count++;
			}
#endif
		}
		/* Allow a four-texel read across the seam. */
		memcpy (front + SKYSIZE, front, 3);
		memcpy (mask + SKYSIZE, mask, 3);
	}
#ifdef WEBSOFT
	r_skyflatcolor = R_SkyPaletteColor (r, g, b, count);
	sky_has_clouds = count != 0;
	lastalpha = -1;	/* A new map can bring a new palette. */
#endif
#if !id68k
	lastshift = -1;
#endif
	r_skymade = 0;

	r_skysource = newsky;
}


#if !id68k
/*
=================
R_MakeSky
=================
*/
void R_MakeSky (void)
{
	int x, y, shift;
#ifdef WEBSOFT
	float alpha = CLAMP (0.0f, r_skyalpha.value, 1.0f);
	int back = R_SkyPhase (r_skyspeed_back.value);
#endif
	r_skymade = 1;
#ifdef WEBSOFT
	/* Quantize each layer independently so a frozen layer never moves
	 * with the other's fractional phase. The span sampler adds the back
	 * phase to both axes, so the tile needs only the relative offset. */
	r_skyphase = back << 16;
	if (!sky_has_clouds || !R_SkyFinite (alpha) || alpha <= 0)
	{
		/* Sample the right half directly, leaving the cached tile intact. */
		r_skysource = newsky + SKYSIZE;
		return;
	}
	r_skysource = newsky;
	shift = (R_SkyPhase (r_skyspeed_front.value) - back) & SKYMASK;
	if (alpha != lastalpha)
	{
		if (alpha < 1)
		{
			memset (skyblend, TRANSPARENT_COLOR, sizeof(skyblend));
			/* Cache holes as the identity row so mixed clouds and
			 * clear sky take the same path on every cache hit. */
			for (x = 0; x < 256; x++)
				skyblend[0][x] = x;
		}
		lastalpha = alpha;
		lastshift = -1;
	}
#else
	shift = (int)(skytime * skyspeed) & SKYMASK;
#endif
	if (shift == lastshift)
		return;
	lastshift = shift;

	for (y = 0; y < SKYSIZE; y++)
	{
		int row = ((y + shift) & SKYMASK) * 131;
		byte *dest = newsky + y * 256;
#ifdef WEBSOFT
		if (alpha < 1)
		{
			const byte *clouds = bottomsky + row;
			for (x = 0; x < SKYSIZE; x++)
				dest[x] = R_SkyBlend (clouds[(x + shift) & SKYMASK],
						      dest[SKYSIZE + x], alpha);
			continue;
		}
#endif
		for (x = 0; x < SKYSIZE; x += 4)
		{
			int ofs = row + ((x + shift) & SKYMASK);
			unsigned int backpixels, mask, clouds;

			/* The shifted row need not be word-aligned. */
			memcpy (&backpixels, dest + SKYSIZE + x, 4);
			memcpy (&mask, bottommask + ofs, 4);
			memcpy (&clouds, bottomsky + ofs, 4);
			backpixels = (backpixels & mask) | clouds;
			memcpy (dest + x, &backpixels, 4);
		}
	}
}
#endif /* !id68k */


#if 0
/*
=================
R_GenSkyTile
=================
*/
void R_GenSkyTile (void *pdest)
{
	int			x, y;
	int			ofs, baseofs;
	int			xshift, yshift;
	unsigned int	*pnewsky;
	unsigned int	*pd;

	xshift = skytime * skyspeed;
	yshift = skytime * skyspeed;

	pnewsky = (unsigned int *)&newsky[0];
	pd = (unsigned int *)pdest;

	for (y = 0; y < SKYSIZE; y++)
	{
		baseofs = ((y + yshift) & SKYMASK) * 131;

// FIXME: clean this up
#if UNALIGNED_OK

		for (x = 0; x < SKYSIZE; x += 4)
		{
			ofs = baseofs + ((x + xshift) & SKYMASK);

		// PORT: unaligned dword access to bottommask and bottomsky

			*pd = (*(pnewsky + (128 / sizeof(unsigned int))) &
						*(unsigned int *)&bottommask[ofs]) |
						*(unsigned int *)&bottomsky[ofs];
			pnewsky++;
			pd++;
		}

#else

		for (x = 0; x < SKYSIZE; x++)
		{
			ofs = baseofs + ((x + xshift) & SKYMASK);

			*(byte *)pd = (*((byte *)pnewsky + 128) &
						*(byte *)&bottommask[ofs]) |
						*(byte *)&bottomsky[ofs];
			pnewsky = (unsigned int *)((byte *)pnewsky + 1);
			pd = (unsigned int *)((byte *)pd + 1);
		}

#endif

		pnewsky += 128 / sizeof(unsigned int);
	}
}


/*
=================
R_GenSkyTile16
=================
*/
void R_GenSkyTile16 (void *pdest)
{
	int			x, y;
	int			ofs, baseofs;
	int			xshift, yshift;
	byte		*pnewsky;
	unsigned short	*pd;

	xshift = skytime * skyspeed;
	yshift = skytime * skyspeed;

	pnewsky = (byte *)&newsky[0];
	pd = (unsigned short *)pdest;

	for (y = 0; y < SKYSIZE; y++)
	{
		baseofs = ((y + yshift) & SKYMASK) * 131;

// FIXME: clean this up
// FIXME: do faster unaligned version?
		for (x = 0; x < SKYSIZE; x++)
		{
			ofs = baseofs + ((x + xshift) & SKYMASK);

			*pd = d_8to16table[(*(pnewsky + 128) &
						*(byte *)&bottommask[ofs]) |
						*(byte *)&bottomsky[ofs]];
			pnewsky++;
			pd++;
		}

		pnewsky += TILE_SIZE;
	}
}
#endif


/*
=============
R_SetSkyFrame
==============
*/
void R_SetSkyFrame (void)
{
#ifndef WEBSOFT
	int		g, s1, s2;
	float	temp;

	skyspeed = iskyspeed;
	skyspeed2 = iskyspeed2;

	g = GreatestCommonDivisor (iskyspeed, iskyspeed2);
	s1 = iskyspeed / g;
	s2 = iskyspeed2 / g;
	temp = SKYSIZE * s1 * s2;

	skytime = cl.time - ((int)(cl.time / temp) * temp);
#endif

	r_skymade = 0;
}

