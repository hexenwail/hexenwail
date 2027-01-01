/* gl_sunshafts_math.h -- crepuscular rays / sun shafts math (GitHub #1304 P2).
 *
 * Pure C99 helpers with no GL or engine dependencies so the math can be
 * exercised standalone by engine/tests/sunshafts_math_test.c and
 * tools/test_sunshafts.py.
 *
 * Follows FTEQW's crepuscular rays parameters (crep_decay 0.94, crep_density,
 * crep_weight 0.2, r_sun_dir default 0.2 0.5 0.8) and projects the map or
 * cvar sun direction into screen-space UVs matching sbloom_vert's bottom-up
 * v_uv convention.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __GL_SUNSHAFTS_MATH_H
#define __GL_SUNSHAFTS_MATH_H

#include <math.h>
#include <stddef.h>
#include <stdio.h>

#define SUNSHAFTS_MIN_SAMPLES		8
#define SUNSHAFTS_MAX_SAMPLES		100
#define SUNSHAFTS_DEFAULT_SAMPLES	48
#define SUNSHAFTS_DEFAULT_INTENSITY	0.75f
#define SUNSHAFTS_DEFAULT_DECAY		0.94f
#define SUNSHAFTS_DEFAULT_DENSITY	0.85f
#define SUNSHAFTS_DEFAULT_WEIGHT	0.20f

static inline int SUNSHAFTS_IsFinite (float x)
{
	return x == x && x - x == 0.0f;
}

static inline float SUNSHAFTS_ClampIntensity (float v)
{
	if (!SUNSHAFTS_IsFinite (v) || v <= 0.0f)
		return 0.0f;
	if (v > 4.0f)
		return 4.0f;
	return v;
}

static inline float SUNSHAFTS_ClampDecay (float v)
{
	if (!SUNSHAFTS_IsFinite (v))
		return SUNSHAFTS_DEFAULT_DECAY;
	if (v < 0.70f)
		return 0.70f;
	if (v > 0.995f)
		return 0.995f;
	return v;
}

static inline float SUNSHAFTS_ClampDensity (float v)
{
	if (!SUNSHAFTS_IsFinite (v))
		return SUNSHAFTS_DEFAULT_DENSITY;
	if (v < 0.10f)
		return 0.10f;
	if (v > 1.50f)
		return 1.50f;
	return v;
}

static inline float SUNSHAFTS_ClampWeight (float v)
{
	if (!SUNSHAFTS_IsFinite (v))
		return SUNSHAFTS_DEFAULT_WEIGHT;
	if (v < 0.01f)
		return 0.01f;
	if (v > 1.0f)
		return 1.0f;
	return v;
}

static inline int SUNSHAFTS_ClampSamples (int n)
{
	if (n < SUNSHAFTS_MIN_SAMPLES)
		return SUNSHAFTS_MIN_SAMPLES;
	if (n > SUNSHAFTS_MAX_SAMPLES)
		return SUNSHAFTS_MAX_SAMPLES;
	return n;
}

/* Parse "x y z" from a cvar string.  Returns 1 if all three components are
 * present and finite, 0 otherwise. */
static inline int SUNSHAFTS_ParseVec3 (const char *s, float out[3])
{
	float	x, y, z;
	char	extra;

	if (!s || !s[0])
		return 0;
	if (sscanf (s, " %f %f %f %c", &x, &y, &z, &extra) != 3)
		return 0;
	if (!SUNSHAFTS_IsFinite (x) || !SUNSHAFTS_IsFinite (y) || !SUNSHAFTS_IsFinite (z))
		return 0;
	out[0] = x;
	out[1] = y;
	out[2] = z;
	return 1;
}

/* Normalize a world-space direction vector.  Returns 1 on success, 0 on
 * degenerate or non-finite input. */
static inline int SUNSHAFTS_NormalizeDir (const float in[3], float out[3])
{
	float	len2, inv;

	if (!SUNSHAFTS_IsFinite (in[0]) || !SUNSHAFTS_IsFinite (in[1]) || !SUNSHAFTS_IsFinite (in[2]))
		return 0;
	len2 = in[0] * in[0] + in[1] * in[1] + in[2] * in[2];
	if (!SUNSHAFTS_IsFinite (len2) || len2 <= 1e-12f)
		return 0;
	inv = 1.0f / sqrtf (len2);
	out[0] = in[0] * inv;
	out[1] = in[1] * inv;
	out[2] = in[2] * inv;
	return 1;
}

/* Normalize a sun colour to [0..1] chromaticity (accepting [0..1], [0..255],
 * or HDR radiance from R_RTLights_Sun).  Returns 1 on non-black finite colour,
 * 0 otherwise. */
static inline int SUNSHAFTS_NormalizeColor (const float in[3], float out[3])
{
	float	r, g, b, m;

	if (!SUNSHAFTS_IsFinite (in[0]) || !SUNSHAFTS_IsFinite (in[1]) || !SUNSHAFTS_IsFinite (in[2]))
		return 0;
	r = in[0] > 0.0f ? in[0] : 0.0f;
	g = in[1] > 0.0f ? in[1] : 0.0f;
	b = in[2] > 0.0f ? in[2] : 0.0f;
	m = r;
	if (g > m) m = g;
	if (b > m) m = b;
	if (m <= 1e-6f)
		return 0;
	if (m > 1.0f)
	{
		float inv = 1.0f / m;
		r *= inv;
		g *= inv;
		b *= inv;
	}
	out[0] = r;
	out[1] = g;
	out[2] = b;
	return 1;
}

/* FTEQW's default r_sun_dir (0.2 0.5 0.8) normalized, and warm default tint. */
static inline void SUNSHAFTS_DefaultDir (float out[3])
{
	const float d[3] = { 0.2f, 0.5f, 0.8f };
	SUNSHAFTS_NormalizeDir (d, out);
}

static inline void SUNSHAFTS_DefaultColor (float out[3])
{
	out[0] = 1.0f;
	out[1] = 0.92f;
	out[2] = 0.78f;
}

static inline float SUNSHAFTS_Smoothstep (float edge0, float edge1, float x)
{
	float	t;

	if (edge1 <= edge0)
		return x >= edge1 ? 1.0f : 0.0f;
	t = (x - edge0) / (edge1 - edge0);
	if (t < 0.0f) t = 0.0f;
	else if (t > 1.0f) t = 1.0f;
	return t * t * (3.0f - 2.0f * t);
}

/* Project a unit world-space direction TOWARD the sun into FBO-space UVs
 * inside `view_uv` = {x0, y0, x1, y1} (bottom-up), returning a smooth view
 * fade in [0..1].  Returns 0 when the sun is behind the camera or too far
 * off-screen for shafts to contribute. */
static inline int SUNSHAFTS_ProjectSun (const float world_mv[16],
					float p00, float p11,
					const float tosun_world[3],
					const float view_uv[4],
					float out_uv[2], float *out_fade)
{
	float	dir[3], ex, ey, ez, fwd;
	float	ndc_x, ndc_y, u, v;
	float	facing, ox, oy, od, edge, fade;

	if (!world_mv || !tosun_world || !view_uv || !out_uv || !out_fade)
		return 0;
	*out_fade = 0.0f;
	if (!SUNSHAFTS_IsFinite (p00) || !SUNSHAFTS_IsFinite (p11) || p00 <= 0.0f || p11 <= 0.0f)
		return 0;
	if (!SUNSHAFTS_NormalizeDir (tosun_world, dir))
		return 0;

	/* Column-major upper 3x3 rotation into right-handed GL eye space (-Z forward). */
	ex = world_mv[0] * dir[0] + world_mv[4] * dir[1] + world_mv[8]  * dir[2];
	ey = world_mv[1] * dir[0] + world_mv[5] * dir[1] + world_mv[9]  * dir[2];
	ez = world_mv[2] * dir[0] + world_mv[6] * dir[1] + world_mv[10] * dir[2];
	fwd = -ez;
	if (!SUNSHAFTS_IsFinite (fwd) || fwd <= 0.05f)
		return 0;

	ndc_x = (p00 * ex) / fwd;
	ndc_y = (p11 * ey) / fwd;
	u = 0.5f + 0.5f * ndc_x;
	v = 0.5f + 0.5f * ndc_y;

	facing = SUNSHAFTS_Smoothstep (0.05f, 0.40f, fwd);
	ox = u < 0.0f ? -u : (u > 1.0f ? u - 1.0f : 0.0f);
	oy = v < 0.0f ? -v : (v > 1.0f ? v - 1.0f : 0.0f);
	od = sqrtf (ox * ox + oy * oy);
	edge = 1.0f - SUNSHAFTS_Smoothstep (0.0f, 0.85f, od);
	fade = facing * edge;
	if (!SUNSHAFTS_IsFinite (fade) || fade <= 0.001f)
		return 0;

	out_uv[0] = view_uv[0] + u * (view_uv[2] - view_uv[0]);
	out_uv[1] = view_uv[1] + v * (view_uv[3] - view_uv[1]);
	*out_fade = fade;
	return 1;
}

#endif /* __GL_SUNSHAFTS_MATH_H */
