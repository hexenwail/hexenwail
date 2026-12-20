/* gl_corona_math.h -- the arithmetic behind r_coronas (#1304 L6)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/* Plain C on floats, shared with the depth snapshot tests. */

#ifndef GL_CORONA_MATH_H
#define GL_CORONA_MATH_H

/* What a dynamic light's flare takes, as FTEQW's CL_AllocDlight gives every
 * dlight: corona 0.25, and gl_flashblendscale's default 0.35 for its size. */
#define CORONA_DLIGHT		0.25f
#define CORONA_DLIGHT_SIZE	0.35f

/* The occlusion disc around a light, world units: a tenth of the flare,
 * between 2 and 8, about a torch flame across.  An occluder must be nearer
 * than the light by CORONA_BIAS to count: a Hexen II light sits inside its
 * own model (flame1.mdl wraps a light_flame's origin, a bracket a
 * light_torch's), a unit inside the wall that holds it, and in depth that
 * has finite precision. */
#define CORONA_TAP_MIN		2.0f
#define CORONA_TAP_MAX		8.0f
#define CORONA_BIAS		16.0f

/* A dynamic light this near a map light's flare is the same light (a wall
 * torch is both), and draws no second one. */
#define CORONA_SAME_LIGHT	48.0f

/* FTEQW R_RenderDlights: none within mindist, so a flare never meets the near
 * plane, then a ramp to full over fadedist.  Returns the factor, 0 = skip. */
static inline float Corona_DistanceFade (float dist, float mindist, float fadedist)
{
	if (dist <= mindist)
		return 0.0f;
	if (dist < mindist + fadedist)
		return (dist - mindist) / fadedist;
	return 1.0f;
}

/* Signed lights can subtract from surfaces, but a flare is additive.
 * An empty flare must not suppress a nearby torch's dynamic flare. */
static inline int Corona_Color (const float rgb[3], float scale, float out[3])
{
	int i;

	for (i = 0; i < 3; i++)
		out[i] = rgb[i] > 0.0f ? rgb[i] * scale : 0.0f;
	return out[0] > 0.0f || out[1] > 0.0f || out[2] > 0.0f;
}

static inline float Corona_TapRadius (float flare_radius)
{
	float	r = flare_radius * 0.1f;

	if (!(r > CORONA_TAP_MIN))
		return CORONA_TAP_MIN;
	return r < CORONA_TAP_MAX ? r : CORONA_TAP_MAX;
}

/* Project positive view distance z to window depth d = za - zb / z,
 * the inverse of R_SoftParticleParams (gl_rmain.c).
 * [0,1] clip space under glClipControl (reversed Z), [-1,1] otherwise, with
 * glDepthRange folded in.  False for an orthographic matrix or an empty
 * range, which have no such pair. */
static inline int Corona_DepthParams (const float proj[16], int clipcontrol,
				      float depthmin, float depthmax, float *za, float *zb)
{
	float	a, b, range = depthmax - depthmin;

	if (proj[11] == 0.0f || proj[14] == 0.0f || range == 0.0f)
		return 0;
	if (clipcontrol)
	{
		a = -proj[10];
		b = -proj[14];
	}
	else
	{
		a = 0.5f - 0.5f * proj[10];
		b = -0.5f * proj[14];
	}
	*za = a * range + depthmin;
	*zb = b * range;
	return 1;
}

#endif	/* GL_CORONA_MATH_H */
