/* gl_projection_math.h -- wide-FOV cubemap projections (GitHub #1304 P4).
 *
 * Pure C99 helpers with no GL or engine dependencies so the math can be
 * exercised standalone by engine/tests/projection_math_test.c and
 * tools/test_projection.py.
 *
 * Matches FTEQW's r_projection modes and ffov cvar:
 *   0: regular rectilinear perspective
 *   1: stereographic
 *   2: fisheye
 *   3: panoramic (cylindrical)
 *   4: Lambert azimuthal equal-area (LAEA)
 *   5: equirectangular (360 x 180)
 *   6: panini
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __GL_PROJECTION_MATH_H
#define __GL_PROJECTION_MATH_H

#include <math.h>
#include <stddef.h>

#define PROJ_RECTILINEAR	0
#define PROJ_STEREOGRAPHIC	1
#define PROJ_FISHEYE		2
#define PROJ_PANORAMA		3
#define PROJ_LAEA		4
#define PROJ_EQUIRECTANGULAR	5
#define PROJ_PANINI		6
#define PROJ_MAX_MODE		6

#define PROJ_MIN_FOV		30.0f
#define PROJ_MAX_FOV		360.0f
#define PROJ_DEFAULT_FOV	120.0f

#define PROJ_MIN_SIZE		128
#define PROJ_MAX_SIZE		1024
#define PROJ_DEFAULT_SIZE	512

#ifndef PROJ_PI
#define PROJ_PI			3.14159265358979323846f
#endif

static inline int PROJ_IsFinite (float x)
{
	return x == x && x - x == 0.0f;
}

static inline int PROJ_ClampMode (int mode)
{
	if (mode < 0 || mode > PROJ_MAX_MODE)
		return PROJ_RECTILINEAR;
	return mode;
}

static inline float PROJ_ClampFov (float fov)
{
	if (!PROJ_IsFinite (fov))
		return PROJ_DEFAULT_FOV;
	if (fov < PROJ_MIN_FOV)
		return PROJ_MIN_FOV;
	if (fov > PROJ_MAX_FOV)
		return PROJ_MAX_FOV;
	return fov;
}

static inline int PROJ_ClampSize (int requested, int hw_max)
{
	int	hi = PROJ_MAX_SIZE;
	int	v, pot;

	if (hw_max >= PROJ_MIN_SIZE && hw_max < hi)
		hi = hw_max;
	v = requested > 0 ? requested : PROJ_DEFAULT_SIZE;
	if (v < PROJ_MIN_SIZE)
		v = PROJ_MIN_SIZE;
	if (v > hi)
		v = hi;
	pot = PROJ_MIN_SIZE;
	while ((pot << 1) <= v)
		pot <<= 1;
	return pot;
}

/* Evaluate camera-local ray (cx=right, cy=up, cz=forward) for FTEQW
 * projection mode 1..6 at normalized viewport coords (u, v) in [-1, 1]
 * (u=+1 right, v=+1 top).  Returns 1 with unit direction in out_dir, or 0
 * when the pixel lies outside the projection disc (LAEA sq > 4 or fisheye
 * angle > PI). */
static inline int PROJ_EvalLocalRay (int mode, float u, float v, float aspect,
				     float ffov_deg, float out_dir[3])
{
	float	cx = 0.0f, cy = 0.0f, cz = 1.0f;
	float	fov = PROJ_ClampFov (ffov_deg);
	float	asp = (PROJ_IsFinite (aspect) && aspect > 0.05f) ? aspect : 1.0f;
	float	len;

	if (!out_dir)
		return 0;
	switch (mode)
	{
	case PROJ_STEREOGRAPHIC:
	{
		float	scale = fov * (1.0f / 90.0f);
		float	dx = u * asp * scale;
		float	dy = v * scale;
		float	div = 1.0f + dx * dx + dy * dy;
		cx = (2.0f * dx) / div;
		cy = (2.0f * dy) / div;
		cz = (1.0f - dx * dx - dy * dy) / div;
		break;
	}
	case PROJ_FISHEYE:
	{
		float	dx = u * asp;
		float	dy = v;
		float	r = sqrtf (dx * dx + dy * dy);
		float	theta = r * 0.5f * (fov * (PROJ_PI / 180.0f));
		if (theta > PROJ_PI)
			return 0;
		if (r > 1e-6f)
		{
			float	st = sinf (theta);
			cx = st * (dx / r);
			cy = st * (dy / r);
			cz = cosf (theta);
		}
		else
		{
			cx = 0.0f;
			cy = 0.0f;
			cz = 1.0f;
		}
		break;
	}
	case PROJ_PANORAMA:
	{
		float	half_rad = 0.5f * (fov * (PROJ_PI / 180.0f));
		float	ang = u * half_rad;
		cx = sinf (ang);
		cy = v * (half_rad / asp);
		cz = cosf (ang);
		break;
	}
	case PROJ_LAEA:
	{
		float	scale = fov * (1.0f / 90.0f);
		float	dx = u * asp * scale;
		float	dy = v * scale;
		float	sq = dx * dx + dy * dy;
		float	k;
		if (sq > 4.0f)
			return 0;
		k = sqrtf (1.0f - sq * 0.25f);
		cx = k * dx;
		cy = k * dy;
		cz = 1.0f - sq * 0.5f;
		break;
	}
	case PROJ_EQUIRECTANGULAR:
	{
		float	lng = u * PROJ_PI;
		float	lat = v * (0.5f * PROJ_PI);
		float	cl = cosf (lat);
		cx = sinf (lng) * cl;
		cy = sinf (lat);
		cz = cosf (lng) * cl;
		break;
	}
	case PROJ_PANINI:
	{
		float	scale = fov * (1.0f / 90.0f);
		float	dx = u * asp * scale;
		float	dy = v * scale;
		float	div = 1.0f + dx * dx + dy * dy;
		cx = (2.0f * dx) / div;
		cy = dy;
		cz = (1.0f - dx * dx - dy * dy) / div;
		break;
	}
	default:
		return 0;
	}

	len = sqrtf (cx * cx + cy * cy + cz * cz);
	if (!PROJ_IsFinite (len) || len <= 1e-6f)
		return 0;
	out_dir[0] = cx / len;
	out_dir[1] = cy / len;
	out_dir[2] = cz / len;
	return 1;
}

/* Transform camera-local ray (right, up, forward) by Quake camera basis
 * (forward, right, up) into world space, then swizzle into the GL cubemap
 * direction matching EnvMap_DynFaceAngles: cube_dir = (-w.y, w.z, w.x). */
static inline void PROJ_LocalToCubeDir (const float local[3],
					const float forward[3],
					const float right[3],
					const float up[3],
					float out_cube[3])
{
	float	wx = local[2] * forward[0] + local[0] * right[0] + local[1] * up[0];
	float	wy = local[2] * forward[1] + local[0] * right[1] + local[1] * up[1];
	float	wz = local[2] * forward[2] + local[0] * right[2] + local[1] * up[2];

	out_cube[0] = -wy;
	out_cube[1] = wz;
	out_cube[2] = wx;
}

#endif /* __GL_PROJECTION_MATH_H */
