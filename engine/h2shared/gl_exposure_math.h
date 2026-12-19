/* gl_exposure_math.h -- the C half of r_hdr_irisadaptation, auto exposure
 * (#1304 P1): what gl_postprocess.c hands the shader.  The per-frame
 * arithmetic itself runs on the GPU, in engine/shaders/exposure.inc, so no
 * frame waits on a readback; these keep its inputs inside what that
 * arithmetic assumes (lo <= hi, rates and dt finite and non-negative) and
 * decide when the eye snaps instead of fading.
 *
 * Plain C with no engine headers, so tools/test_autoexposure.py compiles
 * it on its own beside exposure.inc.
 */
#ifndef GL_EXPOSURE_MATH_H
#define GL_EXPOSURE_MATH_H

/* The exposure range a player can ask for.  The floor keeps an exposure of 0
 * (a black screen that can never recover) out of reach; the ceiling, and the
 * caps on the rates and the multiplier, keep every product finite. */
#define AE_EXPOSURE_FLOOR	0.015625f	/* 1/64 */
#define AE_EXPOSURE_CEIL	64.0f
#define AE_VALUE_CAP		1.0e6f

/* Seconds without a measured frame after which the eye snaps to the scene
 * rather than fading from what it saw before: the first frame, a toggle, a
 * map load, a menu that hid the 3D view. */
#define AE_RESET		0.5f

/* r_hdr_irisadaptation_minvalue / _maxvalue as the shader's [lo, hi]: both
 * inside [AE_EXPOSURE_FLOOR, AE_EXPOSURE_CEIL], hi never below lo.  NaN
 * takes the floor. */
static inline void AE_Bounds (float minvalue, float maxvalue, float *lo, float *hi)
{
	float	l = (minvalue > AE_EXPOSURE_FLOOR) ? minvalue : AE_EXPOSURE_FLOOR;
	float	h;

	if (l > AE_EXPOSURE_CEIL)
		l = AE_EXPOSURE_CEIL;
	h = (maxvalue > l) ? maxvalue : l;
	if (h > AE_EXPOSURE_CEIL)
		h = AE_EXPOSURE_CEIL;
	*lo = l;
	*hi = h;
}

/* A fade rate or the multiplier as the shader gets it: 0 for anything not
 * positive (NaN included), and capped, so neither rate * dt nor
 * multiplier * key can overflow.  A rate of 0 holds the exposure where it is
 * until the next snap, as FTEQW's does. */
static inline float AE_NonNegative (float v)
{
	if (!(v > 0.0f))
		return 0.0f;
	return (v < AE_VALUE_CAP) ? v : AE_VALUE_CAP;
}

/* The frame's step: dt, the seconds since the last measured frame, and
 * whether to snap.  `last` is 0 before the first frame; `world` is the map
 * being drawn, and a new one snaps as well.  Returns 1 to snap (dt 0). */
static inline int AE_Reset (double now, double last, const void *world, const void *last_world,
			    float *dt)
{
	double	d = now - last;

	if (last <= 0.0 || world != last_world || !(d >= 0.0) || d >= AE_RESET)
	{
		*dt = 0.0f;
		return 1;
	}
	*dt = (float)d;
	return 0;
}

#endif /* GL_EXPOSURE_MATH_H */
