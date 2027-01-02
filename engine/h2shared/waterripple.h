/*
 * waterripple.h -- 2D water ripple heightfield simulation (#1304 W3).
 *
 * Pure C99 toroidal 2D damped wave equation on a 128x128 grid covering a
 * 256x256 world-unit tile (2 units per texel).  Particles crossing into
 * CONTENTS_WATER stamp smooth radial impulses into the active heightfield;
 * each fixed step propagates circular waves outward and damps them back to
 * flat rest, sleeping automatically once energy drops below threshold.
 *
 * Encodes gradient (dH/dx, dH/dy) and height H into RGBA8 with exact neutral
 * byte 128 for 0.0 (decoded in GLSL as (val * 255.0 - 128.0) / 127.0) so flat
 * water introduces zero UV drift or tint bias.
 *
 * No engine headers required: gl_waterreflect.c includes this directly and
 * engine/tests/waterripple_test.c gate-tests it standalone.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef H2_WATERRIPPLE_H
#define H2_WATERRIPPLE_H

#include <math.h>
#include <stddef.h>
#include <string.h>

#define WATERRIPPLE_SIZE		128
#define WATERRIPPLE_MASK		(WATERRIPPLE_SIZE - 1)
#define WATERRIPPLE_CELLS		(WATERRIPPLE_SIZE * WATERRIPPLE_SIZE)
#define WATERRIPPLE_WORLD_SPAN		256.0f
#define WATERRIPPLE_STEP_DT		(1.0f / 60.0f)
#define WATERRIPPLE_MAX_STEPS		4
#define WATERRIPPLE_SLEEP_EPS		1e-4f
#define WATERRIPPLE_NEUTRAL_BYTE	128
#define WATERRIPPLE_MAX_DROPS_FRAME	64

typedef struct
{
	float	h[2][WATERRIPPLE_CELLS];
	int	cur;		/* active heightfield buffer: 0 or 1 */
	float	accum;		/* fixed-step accumulator (seconds) */
	int	active;		/* non-zero while wave energy > sleep epsilon */
	int	drops;		/* cumulative drops since last reset */
} waterripple_sim_t;

static inline float WaterRipple_ClampF (float v, float lo, float hi)
{
	if (!(v >= lo))	/* catches NaN too */
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static inline float WaterRipple_ClampStrength (float cvar)
{
	return WaterRipple_ClampF (cvar, 0.0f, 4.0f);
}

static inline float WaterRipple_ClampDamping (float cvar)
{
	return WaterRipple_ClampF (cvar, 0.85f, 0.995f);
}

static inline void WaterRipple_Reset (waterripple_sim_t *sim)
{
	memset (sim, 0, sizeof(*sim));
}

/* Map a world coordinate (positive or negative) onto [0, WATERRIPPLE_SIZE). */
static inline int WaterRipple_WorldToCell (float coord, float span)
{
	float	u;
	int	c;

	if (!(span > 0.0f))
		return 0;
	u = coord / span;
	u -= floorf (u);
	c = (int)(u * (float)WATERRIPPLE_SIZE);
	return c & WATERRIPPLE_MASK;
}

/* Stamp a smooth radial cosine-bell impulse at world (wx, wy). */
static inline void WaterRipple_Drop (waterripple_sim_t *sim, float wx, float wy,
				     float radius_cells, float strength)
{
	int	cx, cy, r, dx, dy;
	float	r2, inv_r;
	float	*buf;

	strength = WaterRipple_ClampF (strength, -1.0f, 1.0f);
	if (strength == 0.0f)
		return;
	radius_cells = WaterRipple_ClampF (radius_cells, 1.0f, 12.0f);
	cx = WaterRipple_WorldToCell (wx, WATERRIPPLE_WORLD_SPAN);
	cy = WaterRipple_WorldToCell (wy, WATERRIPPLE_WORLD_SPAN);
	r = (int)ceilf (radius_cells);
	r2 = radius_cells * radius_cells;
	inv_r = 3.14159265f / radius_cells;
	buf = sim->h[sim->cur];

	for (dy = -r; dy <= r; dy++)
	{
		int y = (cy + dy) & WATERRIPPLE_MASK;
		int row = y * WATERRIPPLE_SIZE;
		for (dx = -r; dx <= r; dx++)
		{
			float d2 = (float)(dx * dx + dy * dy);
			if (d2 <= r2)
			{
				int x = (cx + dx) & WATERRIPPLE_MASK;
				float dist = sqrtf (d2);
				float w = 0.5f + 0.5f * cosf (dist * inv_r);
				float v = buf[row + x] + strength * w;
				buf[row + x] = WaterRipple_ClampF (v, -1.0f, 1.0f);
			}
		}
	}

	sim->active = 1;
	sim->drops++;
}

/* Advance the 2D damped wave equation by one fixed step. */
static inline void WaterRipple_StepOnce (waterripple_sim_t *sim, float damping)
{
	const float	*cur = sim->h[sim->cur];
	float		*prev = sim->h[sim->cur ^ 1];
	float		max_abs = 0.0f;
	int		y, x;

	damping = WaterRipple_ClampDamping (damping);

	for (y = 0; y < WATERRIPPLE_SIZE; y++)
	{
		int y0 = ((y - 1) & WATERRIPPLE_MASK) * WATERRIPPLE_SIZE;
		int y1 = y * WATERRIPPLE_SIZE;
		int y2 = ((y + 1) & WATERRIPPLE_MASK) * WATERRIPPLE_SIZE;
		for (x = 0; x < WATERRIPPLE_SIZE; x++)
		{
			int xl = (x - 1) & WATERRIPPLE_MASK;
			int xr = (x + 1) & WATERRIPPLE_MASK;
			float sum = cur[y1 + xl] + cur[y1 + xr] + cur[y0 + x] + cur[y2 + x];
			float next = (sum * 0.5f - prev[y1 + x]) * damping;
			float a;

			next = WaterRipple_ClampF (next, -1.0f, 1.0f);
			prev[y1 + x] = next;
			a = next < 0.0f ? -next : next;
			if (a > max_abs)
				max_abs = a;
		}
	}

	sim->cur ^= 1;
	if (max_abs <= WATERRIPPLE_SLEEP_EPS)
	{
		memset (sim->h, 0, sizeof(sim->h));
		sim->active = 0;
		sim->accum = 0.0f;
	}
}

/*
 * Advance by elapsed time dt (seconds) using fixed 60 Hz steps (capped at
 * WATERRIPPLE_MAX_STEPS).  Returns the number of simulation steps taken.
 * Idle or paused (dt <= 0) frames return 0 with no work.
 */
static inline int WaterRipple_Advance (waterripple_sim_t *sim, float dt, float damping)
{
	int steps = 0;

	if (!sim->active || !(dt > 0.0f))
		return 0;
	if (dt > WATERRIPPLE_STEP_DT * (float)WATERRIPPLE_MAX_STEPS)
		dt = WATERRIPPLE_STEP_DT * (float)WATERRIPPLE_MAX_STEPS;

	sim->accum += dt;
	while (sim->accum >= WATERRIPPLE_STEP_DT && steps < WATERRIPPLE_MAX_STEPS && sim->active)
	{
		WaterRipple_StepOnce (sim, damping);
		sim->accum -= WATERRIPPLE_STEP_DT;
		steps++;
	}
	return steps;
}

static inline unsigned char WaterRipple_PackSigned (float v)
{
	float	clamped = WaterRipple_ClampF (v, -1.0f, 1.0f);
	float	scaled = clamped * 127.0f;
	int	rounded = (int)(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
	int	b = WATERRIPPLE_NEUTRAL_BYTE + rounded;

	if (b < 1)
		b = 1;
	if (b > 255)
		b = 255;
	return (unsigned char)b;
}

/*
 * Encode the active heightfield into WATERRIPPLE_SIZE x WATERRIPPLE_SIZE RGBA8:
 *   R = central-difference dH/dx * slope_scale
 *   G = central-difference dH/dy * slope_scale
 *   B = height H
 *   A = 255
 * Zero maps to exact byte 128 across R, G, B.
 */
static inline void WaterRipple_EncodeRGBA8 (const waterripple_sim_t *sim,
					    unsigned char *rgba, float slope_scale)
{
	const float	*cur = sim->h[sim->cur];
	int		y, x;

	if (!(slope_scale > 0.0f))
		slope_scale = 1.0f;

	for (y = 0; y < WATERRIPPLE_SIZE; y++)
	{
		int y0 = ((y - 1) & WATERRIPPLE_MASK) * WATERRIPPLE_SIZE;
		int y1 = y * WATERRIPPLE_SIZE;
		int y2 = ((y + 1) & WATERRIPPLE_MASK) * WATERRIPPLE_SIZE;
		unsigned char *dst = rgba + (size_t)y1 * 4u;

		for (x = 0; x < WATERRIPPLE_SIZE; x++, dst += 4)
		{
			int xl = (x - 1) & WATERRIPPLE_MASK;
			int xr = (x + 1) & WATERRIPPLE_MASK;
			float dx = (cur[y1 + xr] - cur[y1 + xl]) * slope_scale;
			float dy = (cur[y2 + x] - cur[y0 + x]) * slope_scale;
			float h  = cur[y1 + x];

			dst[0] = WaterRipple_PackSigned (dx);
			dst[1] = WaterRipple_PackSigned (dy);
			dst[2] = WaterRipple_PackSigned (h);
			dst[3] = 255;
		}
	}
}

#endif /* H2_WATERRIPPLE_H */
