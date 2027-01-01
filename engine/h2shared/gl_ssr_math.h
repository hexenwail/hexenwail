/*
 * gl_ssr_math.h -- screen-space reflections (#200): the pure half
 *
 * Pure logic, no engine header: gl_postprocess.c calls it to sanitize cvars
 * and feed SsrParams, and engine/tests/ssr_math_test.c gate-tests it alone.
 *
 * Copyright (C) 2026  Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_GL_SSR_MATH_H
#define H2_GL_SSR_MATH_H

#include <math.h>

#define	SSR_STRENGTH_DEFAULT	0.6f
#define	SSR_STRENGTH_MAX	1.0f
#define	SSR_STEPS_MIN		8
#define	SSR_STEPS_MAX		64
#define	SSR_STEPS_DEFAULT	32
#define	SSR_DIST_MIN		64.0f
#define	SSR_DIST_MAX		2048.0f
#define	SSR_DIST_DEFAULT	512.0f
#define	SSR_THICKNESS_MIN	2.0f
#define	SSR_THICKNESS_MAX	128.0f
#define	SSR_THICKNESS_DEFAULT	16.0f
#define	SSR_SLOPE_MIN		0.0f
#define	SSR_SLOPE_MAX		0.99f
#define	SSR_SLOPE_DEFAULT	0.85f
#define	SSR_EDGE_MARGIN		0.08f

static inline float SSR_ClampStrength (float v)
{
	if (!(v > 0.0f))
		return 0.0f;
	return v > SSR_STRENGTH_MAX ? SSR_STRENGTH_MAX : v;
}

static inline int SSR_ClampSteps (int v)
{
	if (v <= 0)
		return SSR_STEPS_DEFAULT;
	if (v < SSR_STEPS_MIN)
		return SSR_STEPS_MIN;
	if (v > SSR_STEPS_MAX)
		return SSR_STEPS_MAX;
	return v;
}

static inline float SSR_ClampDist (float v)
{
	if (!(v > 0.0f))
		return SSR_DIST_DEFAULT;
	if (v < SSR_DIST_MIN)
		return SSR_DIST_MIN;
	if (v > SSR_DIST_MAX)
		return SSR_DIST_MAX;
	return v;
}

static inline float SSR_ClampThickness (float v)
{
	if (!(v > 0.0f))
		return SSR_THICKNESS_DEFAULT;
	if (v < SSR_THICKNESS_MIN)
		return SSR_THICKNESS_MIN;
	if (v > SSR_THICKNESS_MAX)
		return SSR_THICKNESS_MAX;
	return v;
}

static inline float SSR_ClampSlope (float v)
{
	if (!(v >= SSR_SLOPE_MIN))
		return SSR_SLOPE_DEFAULT;
	if (v > SSR_SLOPE_MAX)
		return SSR_SLOPE_MAX;
	return v;
}

/*
 * Transform Quake's world-up vector (0, 0, 1) into GL eye space using the
 * column-major world->eye modelview `world_mv` (column 2: indices 8, 9, 10).
 * Falls back to (0, 1, 0) if the matrix is degenerate.
 */
static inline void SSR_WorldUpEye (const float world_mv[16], float out_up[3])
{
	float	x = world_mv[8];
	float	y = world_mv[9];
	float	z = world_mv[10];
	float	len2 = x * x + y * y + z * z;

	if (!(len2 > 1e-12f))
	{
		out_up[0] = 0.0f;
		out_up[1] = 1.0f;
		out_up[2] = 0.0f;
		return;
	}
	{
		float	inv = 1.0f / sqrtf (len2);

		out_up[0] = x * inv;
		out_up[1] = y * inv;
		out_up[2] = z * inv;
	}
}

/*
 * Reconstruct eye-space position from screen UV inside `view = {x0, y0, x1, y1}`,
 * positive eye-space depth `z_eye`, and symmetric frustum diagonal terms
 * `p00 = proj[0]` and `p11 = proj[5]`.
 */
static inline void SSR_ReconstructViewPos (float uv_x, float uv_y,
					   const float view[4],
					   float z_eye, float p00, float p11,
					   float out[3])
{
	float	vw = view[2] - view[0];
	float	vh = view[3] - view[1];
	float	ndc_x = vw > 1e-6f ? 2.0f * (uv_x - view[0]) / vw - 1.0f : 0.0f;
	float	ndc_y = vh > 1e-6f ? 2.0f * (uv_y - view[1]) / vh - 1.0f : 0.0f;

	out[0] = ndc_x * z_eye / p00;
	out[1] = ndc_y * z_eye / p11;
	out[2] = -z_eye;
}

/*
 * Project eye-space position `pos` (camera looks down -Z) back to screen UV
 * inside `view` and positive eye-space depth `*out_z`.  Returns 0 when `pos`
 * is on or behind the eye plane.
 */
static inline int SSR_ProjectViewPos (const float pos[3],
				      const float view[4],
				      float p00, float p11,
				      float out_uv[2], float *out_z)
{
	float	z = -pos[2];
	float	ndc_x, ndc_y;

	if (!(z > 1e-4f))
		return 0;
	ndc_x = pos[0] * p00 / z;
	ndc_y = pos[1] * p11 / z;
	out_uv[0] = view[0] + (ndc_x * 0.5f + 0.5f) * (view[2] - view[0]);
	out_uv[1] = view[1] + (ndc_y * 0.5f + 0.5f) * (view[3] - view[1]);
	*out_z = z;
	return 1;
}

/*
 * Smooth [0, 1] edge attenuation within SSR_EDGE_MARGIN of `view`'s border so
 * reflections fade out cleanly instead of hard-clipping at screen edges.
 */
static inline float SSR_EdgeFade (float uv_x, float uv_y, const float view[4])
{
	float	vw = view[2] - view[0];
	float	vh = view[3] - view[1];
	float	nx, ny, d, t;

	if (!(vw > 1e-6f && vh > 1e-6f))
		return 0.0f;
	nx = (uv_x - view[0]) / vw;
	ny = (uv_y - view[1]) / vh;
	if (nx <= 0.0f || nx >= 1.0f || ny <= 0.0f || ny >= 1.0f)
		return 0.0f;
	d = nx;
	if (1.0f - nx < d) d = 1.0f - nx;
	if (ny < d) d = ny;
	if (1.0f - ny < d) d = 1.0f - ny;
	t = d / SSR_EDGE_MARGIN;
	if (t >= 1.0f)
		return 1.0f;
	return t * t * (3.0f - 2.0f * t);
}

/* Grazing-angle Fresnel weight in [0.25, 1.0] for floor and water SSR. */
static inline float SSR_Fresnel (float ndotv)
{
	float	c = ndotv < 0.0f ? 0.0f : (ndotv > 1.0f ? 1.0f : ndotv);
	float	m = 1.0f - c;

	return 0.25f + 0.75f * m * m * m;
}

#endif /* H2_GL_SSR_MATH_H */
