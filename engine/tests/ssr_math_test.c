/*
 * ssr_math_test.c -- unit tests for screen-space reflections math (#200).
 *
 * Verifies cvar sanitization, world-up eye-space extraction, symmetric
 * frustum view-position reconstruction <-> projection round-trips (including
 * viewsize < 110 sub-rects), edge fade and Fresnel response.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "gl_ssr_math.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int fails;

#define CHECK(cond, msg) do { \
	if (!(cond)) { \
		fprintf (stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, msg); \
		fails++; \
	} \
} while (0)

static void test_clamps (void)
{
	CHECK (SSR_ClampStrength (NAN) == 0.0f, "NaN strength -> 0");
	CHECK (SSR_ClampStrength (-1.0f) == 0.0f, "negative strength -> 0");
	CHECK (SSR_ClampStrength (0.0f) == 0.0f, "0 strength -> 0");
	CHECK (fabsf (SSR_ClampStrength (0.6f) - 0.6f) < 1e-6f, "0.6 strength kept");
	CHECK (SSR_ClampStrength (5.0f) == SSR_STRENGTH_MAX, "strength clamped to max");

	CHECK (SSR_ClampSteps (0) == SSR_STEPS_DEFAULT, "0 steps -> default");
	CHECK (SSR_ClampSteps (-5) == SSR_STEPS_DEFAULT, "neg steps -> default");
	CHECK (SSR_ClampSteps (2) == SSR_STEPS_MIN, "2 steps -> min");
	CHECK (SSR_ClampSteps (32) == 32, "32 steps kept");
	CHECK (SSR_ClampSteps (999) == SSR_STEPS_MAX, "999 steps -> max");

	CHECK (SSR_ClampDist (NAN) == SSR_DIST_DEFAULT, "NaN dist -> default");
	CHECK (SSR_ClampDist (0.0f) == SSR_DIST_DEFAULT, "0 dist -> default");
	CHECK (SSR_ClampDist (10.0f) == SSR_DIST_MIN, "10 dist -> min");
	CHECK (SSR_ClampDist (9999.0f) == SSR_DIST_MAX, "9999 dist -> max");

	CHECK (SSR_ClampThickness (NAN) == SSR_THICKNESS_DEFAULT, "NaN thickness -> default");
	CHECK (SSR_ClampThickness (0.5f) == SSR_THICKNESS_MIN, "0.5 thickness -> min");
	CHECK (SSR_ClampThickness (500.0f) == SSR_THICKNESS_MAX, "500 thickness -> max");

	CHECK (SSR_ClampSlope (NAN) == SSR_SLOPE_DEFAULT, "NaN slope -> default");
	CHECK (SSR_ClampSlope (-0.5f) == SSR_SLOPE_DEFAULT, "neg slope -> default");
	CHECK (SSR_ClampSlope (0.0f) == 0.0f, "0 slope allowed");
	CHECK (SSR_ClampSlope (1.5f) == SSR_SLOPE_MAX, "slope clamped to max");
}

static void test_world_up_and_projection (void)
{
	/* Standard Quake identity camera (angles 0,0,0):
	 * (wx, wy, wz) -> (-wy, wz, -wx), so column 2 is (0, 1, 0). */
	const float	mv_level[16] = {
		 0, 0,-1, 0,
		-1, 0, 0, 0,
		 0, 1, 0, 0,
		 0, 0, 0, 1
	};
	/* Pitched down 30 deg: world +Z tilts toward eye +Y and -Z. */
	const float	s30 = sinf (30.0f * (float)M_PI / 180.0f);
	const float	c30 = cosf (30.0f * (float)M_PI / 180.0f);
	const float	mv_pitch[16] = {
		 0, -s30, -c30, 0,
		-1,    0,    0, 0,
		 0,  c30, -s30, 0,
		 0,    0,    0, 1
	};
	const float	mv_zero[16] = { 0 };
	float		up[3];

	SSR_WorldUpEye (mv_level, up);
	CHECK (fabsf (up[0]) < 1e-6f && fabsf (up[1] - 1.0f) < 1e-6f && fabsf (up[2]) < 1e-6f,
	       "level camera world up is eye +Y");

	SSR_WorldUpEye (mv_pitch, up);
	CHECK (fabsf (up[0]) < 1e-6f && fabsf (up[1] - c30) < 1e-5f && fabsf (up[2] + s30) < 1e-5f,
	       "pitched camera world up matches column 2");

	SSR_WorldUpEye (mv_zero, up);
	CHECK (fabsf (up[0]) < 1e-6f && fabsf (up[1] - 1.0f) < 1e-6f && fabsf (up[2]) < 1e-6f,
	       "degenerate matrix falls back to (0, 1, 0)");

	/* Round-trip ReconstructViewPos <-> ProjectViewPos across full and sub-rect views. */
	const float	views[2][4] = {
		{ 0.0f, 0.0f, 1.0f, 1.0f },
		{ 0.1f, 0.2f, 0.9f, 0.95f },
	};
	const float	p00 = 1.0f / tanf (90.0f * 0.5f * (float)M_PI / 180.0f);
	const float	p11 = 1.0f / tanf (73.74f * 0.5f * (float)M_PI / 180.0f);

	for (int vi = 0; vi < 2; vi++)
	{
		for (int ix = 1; ix <= 5; ix++)
		{
			for (int iy = 1; iy <= 5; iy++)
			{
				float	u = views[vi][0] + (views[vi][2] - views[vi][0]) * (ix / 6.0f);
				float	v = views[vi][1] + (views[vi][3] - views[vi][1]) * (iy / 6.0f);
				float	z = 12.0f + ix * 37.0f + iy * 19.0f;
				float	pos[3], uv_out[2], z_out = 0.0f;

				SSR_ReconstructViewPos (u, v, views[vi], z, p00, p11, pos);
				CHECK (fabsf (pos[2] + z) < 1e-4f, "reconstructed z is -z_eye");
				CHECK (SSR_ProjectViewPos (pos, views[vi], p00, p11, uv_out, &z_out) == 1,
				       "projection of in-front point succeeds");
				CHECK (fabsf (uv_out[0] - u) < 1e-5f && fabsf (uv_out[1] - v) < 1e-5f,
				       "UV round-trip must be exact");
				CHECK (fabsf (z_out - z) < 1e-4f, "depth round-trip must be exact");
			}
		}
	}

	/* Point behind eye must fail projection. */
	{
		const float	behind[3] = { 10.0f, 5.0f, 12.0f };
		float		uv_out[2], z_out;

		CHECK (SSR_ProjectViewPos (behind, views[0], p00, p11, uv_out, &z_out) == 0,
		       "point behind camera fails projection");
	}
}

static void test_edge_and_fresnel (void)
{
	const float	view[4] = { 0.1f, 0.2f, 0.9f, 0.8f };
	float		f_center, f_near, f_out;

	f_center = SSR_EdgeFade (0.5f, 0.5f, view);
	f_near = SSR_EdgeFade (0.11f, 0.5f, view);
	f_out = SSR_EdgeFade (0.05f, 0.5f, view);
	CHECK (fabsf (f_center - 1.0f) < 1e-6f, "center has full edge fade 1.0");
	CHECK (f_near > 0.0f && f_near < 1.0f, "margin smoothly attenuates");
	CHECK (f_out == 0.0f, "outside view has 0 edge fade");

	CHECK (fabsf (SSR_Fresnel (1.0f) - 0.25f) < 1e-6f, "normal incidence Fresnel is 0.25");
	CHECK (fabsf (SSR_Fresnel (0.0f) - 1.0f) < 1e-6f, "grazing incidence Fresnel is 1.0");
	CHECK (SSR_Fresnel (0.2f) > SSR_Fresnel (0.8f), "Fresnel increases at grazing angles");
}

int main (void)
{
	test_clamps ();
	test_world_up_and_projection ();
	test_edge_and_fresnel ();
	if (fails)
	{
		fprintf (stderr, "ssr_math_test: %d failure(s)\n", fails);
		return 1;
	}
	printf ("PASS ssr_math_test (#200)\n");
	return 0;
}
