/*
 * d_part.c -- software driver module for drawing particles.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2007-2012  O.Sezer <sezero@users.sourceforge.net>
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

#include "quakedef.h"
#include "d_local.h"


/*
==============
D_EndParticles
==============
*/
void D_EndParticles (void)
{
// not used by software driver
}


/*
==============
D_StartParticles
==============
*/
void D_StartParticles (void)
{
// not used by software driver
}


#if	!id386 && !id68k

static inline void D_ParticleSpan (byte *pdest, short *pz, int start, int end,
				   int izi, int color, qboolean is_trans)
{
	int	x;

	for (x = start; x < end; x++)
	{
		if (pz[x] <= izi)
		{
			pz[x] = izi;
			pdest[x] = is_trans ? transTable[color + pdest[x]] : color;
		}
	}
}

/* Walk from the middle to the edge, mirroring each span. Test pixel
 * centres in doubled coordinates against the aspect-corrected ellipse.
 * The inset only increases; no square roots or per-pixel mask tests.
 * At MAXWIDTH the largest footprint is 16 by 32. */
static void D_DrawRoundParticle (byte *dest, short *depth, int width, int height,
				int izi, int color, qboolean is_trans)
{
	int	y, inset = 0;
	int	h2 = height * height;

	for (y = (height - 1) >> 1; y >= 0; y--)
	{
		int	dy = height - 1 - 2 * y;
		int	limit = width * width * (h2 - dy * dy);
		int	dx = width - 1 - 2 * inset;

		while (dx * dx * h2 > limit)
		{
			inset++;
			dx -= 2;
		}
		/* A 3x3 disc otherwise includes all four corners. */
		if (width == 3 && height == 3 && y == 0)
			inset = 1;

		D_ParticleSpan (dest + y * screenwidth, depth + y * d_zwidth,
				inset, width - inset, izi, color, is_trans);
		if (dy)	/* blend the centre row only once */
		{
			int	bottom = height - 1 - y;
			D_ParticleSpan (dest + bottom * screenwidth, depth + bottom * d_zwidth,
					inset, width - inset, izi, color, is_trans);
		}
	}
}


/*
==============
D_DrawParticle
==============
*/
void D_DrawParticle (particle_t *pparticle)
{
	vec3_t	local, transformed;
	float	zi;
	byte	*pdest;
	short	*pz;
	int		izi, pix, count, u, v;
	int		color;
	qboolean	is_trans;

// transform point
	VectorSubtract (pparticle->org, r_origin, local);

	transformed[0] = DotProduct(local, r_pright);
	transformed[1] = DotProduct(local, r_pup);
	transformed[2] = DotProduct(local, r_ppn);

	if (transformed[2] < PARTICLE_Z_CLIP)
		return;

// project the point
// FIXME: preadjust xcenter and ycenter
	zi = 1.0 / transformed[2];
	u = (int)(xcenter + zi * transformed[0] + 0.5);
	v = (int)(ycenter - zi * transformed[1] + 0.5);

	if ((v > d_vrectbottom_particle) || (u > d_vrectright_particle) ||
	    (v < d_vrecty) || (u < d_vrectx))
	{
		return;
	}

	pz = d_pzbuffer + (d_zwidth * v) + u;
	pdest = d_viewbuffer + d_scantable[v] + u;
	izi = (int)(zi * 0x8000);

	pix = izi >> d_pix_shift;
	if (pix < d_pix_min)
		pix = d_pix_min;
	else if (pix > d_pix_max)
		pix = d_pix_max;

	/* clamp color to 0-511: particle->type 10 and 11 (pt_c_explode
	 * and pt_c_explode2, e.g. Crusader's ice particles hitting a
	 * wall) lead to negative values, because R_UpdateParticles ()
	 * decrements their color against time. */
	color = ((int) pparticle->color) & 0x01ff;
	if ((is_trans = (color >= 256)))
		color = (color - 256) << 8;	/* << 8 for transTable idx */

	count = (pix << d_y_aspect_shift) >> d_y_aspect_rshift;
	if (gl_particles.integer)
	{
		if (pix >= 3 && count >= 3)
		{
			D_DrawRoundParticle (pdest, pz, pix, count, izi, color, is_trans);
			return;
		}
		if (!count)
			count = 1;
	}

	switch (pix)
	{
	case 1:
		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = (!is_trans) ? color : transTable[color + pdest[0]];
			}
		}
		break;

	case 2:
		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = (!is_trans) ? color : transTable[color + pdest[0]];
			}
			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = (!is_trans) ? color : transTable[color + pdest[1]];
			}
		}
		break;

	case 3:
		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = (!is_trans) ? color : transTable[color + pdest[0]];
			}
			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = (!is_trans) ? color : transTable[color + pdest[1]];
			}
			if (pz[2] <= izi)
			{
				pz[2] = izi;
				pdest[2] = (!is_trans) ? color : transTable[color + pdest[2]];
			}
		}
		break;

	case 4:
		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = (!is_trans) ? color : transTable[color + pdest[0]];
			}
			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = (!is_trans) ? color : transTable[color + pdest[1]];
			}
			if (pz[2] <= izi)
			{
				pz[2] = izi;
				pdest[2] = (!is_trans) ? color : transTable[color + pdest[2]];
			}
			if (pz[3] <= izi)
			{
				pz[3] = izi;
				pdest[3] = (!is_trans) ? color : transTable[color + pdest[3]];
			}
		}
		break;

	default:
		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			D_ParticleSpan (pdest, pz, 0, pix, izi, color, is_trans);
		}
		break;
	}
}

#endif	/* !id386 */

