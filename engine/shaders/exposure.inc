/* exposure.inc -- the arithmetic of r_hdr_irisadaptation, auto exposure
 * (#1304 P1): what exposure a frame asks for, and how far the eye moves
 * toward it in one frame.  sexposure_frag.glsl is its only shader reader.
 *
 * Written in the subset GLSL and C share -- float scalars, clamp, exp2,
 * log2 -- so tools/test_autoexposure.py compiles this exact file as C and
 * checks it against FTEQW's R_UpdateHDR (engine/gl/gl_rlight.c) and its
 * own mutants.  Keep it that way: no vectors, no swizzles, no integer
 * literals where GLSL ES wants a float.
 */
#ifndef EXPOSURE_INC
#define EXPOSURE_INC

/* The frame luminance r_hdr_irisadaptation_multiplier 1 maps to an exposure
 * of 1.  FTEQW divides the multiplier by the light at the player's feet, in
 * lightmap units of 256; this engine measures the rendered frame instead,
 * whose geometric mean is about 0.08 in a lit Hexen II room (demo1, 18 views
 * at r_hdr 0).  So FTEQW's default multiplier 2 keeps such a room at 1, as
 * it keeps a light-200 floor at about 1 in FTEQW. */
const float AE_KEY = 0.04;

/* The darkest luminance the log average sees, so a black pixel is a finite
 * log and a black frame asks for r_hdr_irisadaptation_maxvalue, not NaN. */
const float AE_FLOOR = 0.0001;

/* Rec. 709 luma of one scene colour, as log2 for the geometric mean. */
float AE_LogLuma (float r, float g, float b)
{
	return log2 (max (0.2126 * r + 0.7152 * g + 0.0722 * b, AE_FLOOR));
}

/* The exposure a frame whose mean log2 luminance is logavg asks for: the
 * multiplier over the frame's light, held to [lo, hi] -- FTEQW's
 * bound (minvalue, multiplier / lev, maxvalue). */
float AE_Target (float logavg, float multiplier, float lo, float hi)
{
	return clamp (multiplier * AE_KEY / exp2 (logavg), lo, hi);
}

/* One frame of the eye: from prev toward target, at most up * dt brighter
 * (into the dark) or down * dt darker (into the light), then held to
 * [lo, hi] -- FTEQW's fade_up / fade_down, in exposure per second.  The C
 * side keeps up, down and dt non-negative and lo <= hi, so neither clamp
 * has its bounds crossed. */
float AE_Step (float prev, float target, float dt, float up, float down, float lo, float hi)
{
	return clamp (clamp (target, prev - down * dt, prev + up * dt), lo, hi);
}

#endif /* EXPOSURE_INC */
