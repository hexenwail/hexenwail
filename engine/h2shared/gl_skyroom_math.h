/* gl_skyroom_math.h -- skyroom camera and worldspawn/cvar parsing (GitHub #1304 S1).
 *
 * Pure C99 helpers with no GL or engine dependencies so the math can be
 * exercised standalone by engine/tests/skyroom_math_test.c and
 * tools/test_skyroom.py.
 *
 * Matches FTEQW's skyroom / _skyroom specification:
 *   "x y z [parallax_scale [spin_deg_per_sec [ax ay az]]]"
 *   skyroom_pos = origin + parallax_scale * vieworg
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __GL_SKYROOM_MATH_H
#define __GL_SKYROOM_MATH_H

#include <math.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
	int	enabled;
	float	origin[3];
	float	scale;		/* parallax movement scale in [0, 1] */
	float	spin_speed;	/* yaw rotation in degrees/sec */
} skyroom_cfg_t;

static inline int SKYROOM_IsFinite (float x)
{
	return x == x && x - x == 0.0f;
}

static inline float SKYROOM_ClampScale (float s)
{
	if (!SKYROOM_IsFinite (s) || s <= 0.0f)
		return 0.0f;
	if (s > 1.0f)
		return 1.0f;
	return s;
}

/* Parse a worldspawn _skyroom / skyroom value or the `skyroom` cvar string.
 * Accepts "x y z [scale [spin_deg [ax ay az]]]".
 * Returns 1 on valid input (setting out->enabled = 1), 0 otherwise (zeroing *out). */
static inline int SKYROOM_Parse (const char *s, skyroom_cfg_t *out)
{
	float	x = 0.0f, y = 0.0f, z = 0.0f;
	float	scale = 0.0f, spin = 0.0f;
	float	ax = 0.0f, ay = 0.0f, az = 0.0f;
	char	extra;
	int	n;

	if (!out)
		return 0;
	out->enabled = 0;
	out->origin[0] = out->origin[1] = out->origin[2] = 0.0f;
	out->scale = 0.0f;
	out->spin_speed = 0.0f;
	if (!s || !s[0])
		return 0;

	n = sscanf (s, " %f %f %f %f %f %f %f %f %c",
		    &x, &y, &z, &scale, &spin, &ax, &ay, &az, &extra);
	if (n < 3 || n > 8)
		return 0;
	if (!SKYROOM_IsFinite (x) || !SKYROOM_IsFinite (y) || !SKYROOM_IsFinite (z))
		return 0;
	if (n >= 4 && !SKYROOM_IsFinite (scale))
		return 0;
	if (n >= 5 && !SKYROOM_IsFinite (spin))
		return 0;
	if (n >= 6 && (!SKYROOM_IsFinite (ax) || (n >= 7 && !SKYROOM_IsFinite (ay)) ||
		       (n >= 8 && !SKYROOM_IsFinite (az))))
		return 0;

	out->enabled = 1;
	out->origin[0] = x;
	out->origin[1] = y;
	out->origin[2] = z;
	out->scale = (n >= 4) ? SKYROOM_ClampScale (scale) : 0.0f;
	out->spin_speed = (n >= 5) ? spin : 0.0f;
	return 1;
}

/* Compute the skyroom camera origin and angles from the active config and
 * main player camera.  Returns 1 on success, 0 if disabled or invalid. */
static inline int SKYROOM_Camera (const skyroom_cfg_t *cfg,
				  const float vieworg[3], const float viewangles[3],
				  double time, float out_org[3], float out_angles[3])
{
	double	yaw_off;

	if (!cfg || !cfg->enabled || !vieworg || !viewangles || !out_org || !out_angles)
		return 0;
	out_org[0] = cfg->origin[0] + cfg->scale * vieworg[0];
	out_org[1] = cfg->origin[1] + cfg->scale * vieworg[1];
	out_org[2] = cfg->origin[2] + cfg->scale * vieworg[2];
	if (!SKYROOM_IsFinite (out_org[0]) || !SKYROOM_IsFinite (out_org[1]) ||
	    !SKYROOM_IsFinite (out_org[2]))
		return 0;

	yaw_off = (cfg->spin_speed != 0.0f && time == time)
		? fmod ((double) cfg->spin_speed * time, 360.0) : 0.0;
	out_angles[0] = viewangles[0];
	out_angles[1] = viewangles[1] + (float) yaw_off;
	out_angles[2] = viewangles[2];
	return 1;
}

#endif /* __GL_SKYROOM_MATH_H */
