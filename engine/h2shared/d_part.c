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

static inline void D_ParticleSpan (int y, int start, int end, int izi, int color, qboolean is_trans)
{
	int	x;
	byte	*pdest = d_viewbuffer + d_scantable[y];
	short	*pz = d_pzbuffer + d_zwidth * y;
	const byte *blend = is_trans ? transTable + color : NULL;

#if defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 8)
#pragma GCC unroll 4
#endif
	for (x = start; x < end; x++)
	{
		if (pz[x] <= izi)
		{
			pz[x] = izi;
			pdest[x] = blend ? blend[pdest[x]] : color;
		}
	}
}

/* D_ViewChanged rounds the viewport width / 80 and can double the
 * height for pixel aspect. Each width has one height in a given view. */
enum { MAX_PARTICLE_WIDTH = (MAXWIDTH + 40) / 80 };
typedef struct {
	int height;
	byte inset[2 * MAX_PARTICLE_WIDTH];
} particle_shape_t;

/* Test pixel centres in doubled coordinates, mirroring each span. */
static void D_BuildParticleShape (particle_shape_t *shape, int width, int height)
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
		shape->inset[y] = shape->inset[height - 1 - y] = inset;
	}
	shape->height = height;
}

static void D_DrawRoundParticle (int u, int v, int width, int height,
				int izi, int color, qboolean is_trans)
{
	static particle_shape_t shapes[MAX_PARTICLE_WIDTH + 1];
	particle_shape_t *shape = &shapes[width];
	int top = q_max (v, r_refdef.vrect.y);
	int bottom = q_min (v + height, r_refdef.vrectbottom);
	int y;

	if (shape->height != height)
		D_BuildParticleShape (shape, width, height);

	if (u >= r_refdef.vrect.x && u + width <= r_refdef.vrectright)
	{
		for (y = top; y < bottom; y++)
		{
			int inset = shape->inset[y - v];
			D_ParticleSpan (y, u + inset, u + width - inset, izi, color, is_trans);
		}
		return;
	}
	for (y = top; y < bottom; y++)
	{
		int inset = shape->inset[y - v];
		int left = q_max (r_refdef.vrect.x, u + inset);
		int right = q_min (r_refdef.vrectright, u + width - inset);
		D_ParticleSpan (y, left, right, izi, color, is_trans);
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
	float	zi, x, y;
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

	/* Reject offscreen footprints before converting to pixel coordinates.
	 * A small particle can reach the last column even when a large one
	 * would extend past it. */
	zi = 1.0f / transformed[2];
	x = xcenter + zi * transformed[0] + 0.5f;
	y = ycenter - zi * transformed[1] + 0.5f;
	if (x >= r_refdef.vrectright || y >= r_refdef.vrectbottom)
		return;
	izi = (int)(zi * 0x8000);

	pix = izi >> d_pix_shift;
	if (pix < d_pix_min)
		pix = d_pix_min;
	else if (pix > d_pix_max)
		pix = d_pix_max;
	count = (pix << d_y_aspect_shift) >> d_y_aspect_rshift;
	if (!count)
		count = 1;
	if (x < r_refdef.vrect.x - pix + 1 || y < r_refdef.vrect.y - count + 1)
		return;

	/* clamp color to 0-511: particle->type 10 and 11 (pt_c_explode
	 * and pt_c_explode2, e.g. Crusader's ice particles hitting a
	 * wall) lead to negative values, because R_UpdateParticles ()
	 * decrements their color against time. */
	color = ((int) pparticle->color) & 0x01ff;
	if ((is_trans = (color >= 256)))
		color = (color - 256) << 8;	/* << 8 for transTable idx */

	/* A single pixel that survived footprint clipping is fully visible.
	 * Its coordinates are nonnegative, so truncation is floor. */
	if (pix == 1 && count == 1)
	{
		u = (int)x;
		D_ParticleSpan ((int)y, u, u + 1, izi, color, is_trans);
		return;
	}

	u = (int)floorf (x);
	v = (int)floorf (y);
	if (gl_particles.integer && pix >= 3 && count >= 3)
		D_DrawRoundParticle (u, v, pix, count, izi, color, is_trans);
	else
	{
		int left = q_max (u, r_refdef.vrect.x);
		int right = q_min (u + pix, r_refdef.vrectright);
		int bottom = q_min (v + count, r_refdef.vrectbottom);
		for (v = q_max (v, r_refdef.vrect.y); v < bottom; v++)
			D_ParticleSpan (v, left, right, izi, color, is_trans);
	}
}

#endif	/* !id386 */

