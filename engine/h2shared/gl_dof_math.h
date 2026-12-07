/* gl_dof_math.h -- r_dof's depth and circle-of-confusion arithmetic
 *
 * Plain C, no engine headers, so tools/test_dof.py can compile it on its own
 * and check it.  engine/shaders/sdof_frag.glsl does the same arithmetic per
 * pixel; the test pins the two spellings together.  GitHub #181.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef GL_DOF_MATH_H
#define GL_DOF_MATH_H

#include <math.h>

/* The largest blur radius, at r_dof_strength 1, as a fraction of the scene
 * height: 6 pixels at 600 lines, 11 at 1080.  A fraction rather than pixels
 * so r_scale and the window size change how fine the blur is, not how much
 * of the view it covers. */
#define DOF_COC_FRAC		0.01f
#define DOF_STRENGTH_MAX	4.0f
#define DOF_RANGE_MIN		1.0f
#define DOF_FOCUS_MIN		1.0f

/* Gather taps per pixel, on a golden-angle disc (sdof_frag.glsl). */
#define DOF_TAPS		16

/* Auto-focus follows the depth under the crosshair with this time constant
 * (seconds), so a glance past a pillar edge eases instead of popping.  After
 * DOF_FOCUS_RESET seconds without a DOF frame it snaps instead. */
#define DOF_FOCUS_TAU		0.1f
#define DOF_FOCUS_RESET		0.5f

/* The share of the depth range R_ViewModelBegin (gl_rmain.c) squeezes the
 * viewmodel into.  Its pixels sit at depths no world surface the player can
 * reach does, so DOF_ViewmodelCutoff finds them and DOF_CoC keeps them sharp. */
#define DOF_VIEWMODEL_SLICE	0.3f

/* The constants that turn a depth-buffer value d into a positive view-space
 * distance, z = zb / (za - d), for the projection GL_Frustum (gl_matrix.c)
 * builds from znear and zfar: reversed-Z [0,1] clip space when `reversed`,
 * [-1,1] otherwise, with glDepthRange (dmin, dmax) folded in.  The same
 * derivation as R_SoftParticleParams (gl_rmain.c), there from the live
 * matrix.  Returns 0 for a degenerate input. */
static inline int DOF_DepthParams (float znear, float zfar, int reversed,
				   float dmin, float dmax, float *za, float *zb)
{
	double	p22, p23, a, b;
	double	range = (double)dmax - (double)dmin;

	if (znear <= 0.0f || zfar <= znear || range == 0.0)
		return 0;
	if (reversed)
	{
		p22 = znear / ((double)zfar - znear);
		p23 = (double)zfar * znear / ((double)zfar - znear);
		a = -p22;
		b = -p23;
	}
	else
	{
		p22 = -((double)zfar + znear) / ((double)zfar - znear);
		p23 = -2.0 * zfar * znear / ((double)zfar - znear);
		a = 0.5 - 0.5 * p22;
		b = -0.5 * p23;
	}
	*za = (float)(a * range + dmin);
	*zb = (float)(b * range);
	return 1;
}

/* A depth outside the view's own slice of the range (the far half's clear
 * value while the mirror pass splits it, R_Clear) comes out negative: read
 * it as beyond the far plane, not as something at the eye. */
#define DOF_BEYOND_FAR		1.0e30f

static inline float DOF_LinearDepth (float d, float za, float zb)
{
	float	z = zb / (za - d);

	return (z > 0.0f) ? z : DOF_BEYOND_FAR;
}

/* The distance the edge of the viewmodel's depth slice reads as.  Nearer than
 * this is the viewmodel (or the few units in front of the near plane, which
 * the player's own hull keeps the world out of). */
static inline float DOF_ViewmodelCutoff (int reversed, float dmin, float dmax,
					 float za, float zb)
{
	float	range = dmax - dmin;
	float	d = reversed ? dmax - DOF_VIEWMODEL_SLICE * range
			     : dmin + DOF_VIEWMODEL_SLICE * range;
	return DOF_LinearDepth (d, za, zb);
}

/* Blur at distance z, 0 (sharp) .. 1 (the full radius): zero at the focus
 * distance, rising linearly to 1 at `range` units either side of it.  The
 * viewmodel is never blurred. */
static inline float DOF_CoC (float z, float focus, float range, float vmcut)
{
	float	t;

	if (z <= vmcut)
		return 0.0f;
	if (range < DOF_RANGE_MIN)
		range = DOF_RANGE_MIN;
	t = fabsf (z - focus) / range;
	return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
}

/* The full blur radius in scene pixels. */
static inline float DOF_MaxCoCPixels (float strength, int height)
{
	if (!(strength > 0.0f))
		strength = 0.0f;
	else if (strength > DOF_STRENGTH_MAX)
		strength = DOF_STRENGTH_MAX;
	return strength * DOF_COC_FRAC * (float)height;
}

/* How far this frame moves the auto-focus toward the depth under the
 * crosshair: 1 snaps (the first frame, or after a gap), 0 holds. */
static inline float DOF_FocusAlpha (float dt)
{
	if (!(dt > 0.0f))
		return 0.0f;
	if (dt >= DOF_FOCUS_RESET)
		return 1.0f;
	return 1.0f - expf (-dt / DOF_FOCUS_TAU);
}

/* One gather tap's weight (sdof_frag.glsl), all in pixels: the tap's own
 * circle, this pixel's, and how far the tap is.  It counts only as far as its
 * circle reaches past the tap's distance, so a sharp tap (circle 0) adds
 * nothing and an in-focus pixel stays its own colour at any strength, and
 * the weight goes to 0 smoothly as the strength does.  A tap behind this
 * pixel is held to twice this pixel's circle, so a blurred background does
 * not wash over an in-focus edge in front of it. */
static inline float DOF_TapWeight (float coc, float coc0, float r, int behind)
{
	float	w;

	if (behind && coc > 2.0f * coc0)
		coc = 2.0f * coc0;
	w = coc - r;
	return w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
}

/* Whether an auto-focus tap counts: not the viewmodel, and not at or past
 * the far plane (nothing drawn there, or the mirror pass's other half). */
static inline int DOF_FocusCounts (float z, float vmcut, float zfar)
{
	return z > vmcut && z < zfar * 0.99f;
}

/* The auto-focus distance after one frame: the counted taps' mean, eased
 * from `prev`; with no tap counting it holds `prev`.  Never past the far
 * plane, so nothing can carry DOF_BEYOND_FAR into the ease. */
static inline float DOF_FocusStep (float prev, float sum, int n, float alpha, float zfar)
{
	float	target = (n > 0) ? sum / (float)n : prev;

	if (target > zfar)
		target = zfar;
	if (prev > zfar)
		prev = zfar;
	return (alpha >= 1.0f) ? target : prev + (target - prev) * alpha;
}

/* r_dof_focus as the shader takes it: > 0 a fixed distance, 0 auto. */
static inline float DOF_ManualFocus (float cvar)
{
	if (!(cvar > 0.0f))
		return 0.0f;
	return cvar < DOF_FOCUS_MIN ? DOF_FOCUS_MIN : cvar;
}

#endif	/* GL_DOF_MATH_H */
