/* Standalone math test for gl_projection_math.h (GitHub #1304 P4). */
#include <math.h>
#include <stdio.h>
#include "gl_projection_math.h"

static int failures;

static void check (int cond, const char *msg)
{
	if (!cond)
	{
		printf ("FAIL: %s\n", msg);
		failures++;
	}
}

static int nearf (float a, float b, float eps)
{
	return fabsf (a - b) <= eps;
}

int main (void)
{
	float	nan_v = 0.0f / 0.0f;
	float	d[3], c[3];
	/* Standard Quake camera looking +X: forward=(1,0,0), right=(0,-1,0), up=(0,0,1). */
	float	fwd[3] = { 1, 0, 0 }, right[3] = { 0, -1, 0 }, up[3] = { 0, 0, 1 };
	int	m;

	/* 1. Clamps */
	check (PROJ_ClampMode (-1) == 0, "negative mode -> 0");
	check (PROJ_ClampMode (7) == 0, "out-of-range mode -> 0");
	for (m = 0; m <= PROJ_MAX_MODE; m++)
		check (PROJ_ClampMode (m) == m, "valid mode preserved");

	check (nearf (PROJ_ClampFov (nan_v), PROJ_DEFAULT_FOV, 1e-5f), "NaN ffov -> default");
	check (nearf (PROJ_ClampFov (5.0f), PROJ_MIN_FOV, 1e-5f), "low ffov clamped");
	check (nearf (PROJ_ClampFov (999.0f), PROJ_MAX_FOV, 1e-5f), "high ffov clamped");
	check (nearf (PROJ_ClampFov (150.0f), 150.0f, 1e-5f), "in-range ffov preserved");

	check (PROJ_ClampSize (0, 2048) == PROJ_DEFAULT_SIZE, "zero size -> default");
	check (PROJ_ClampSize (64, 2048) == PROJ_MIN_SIZE, "min size clamp");
	check (PROJ_ClampSize (4096, 2048) == PROJ_MAX_SIZE, "max size clamp");
	check (PROJ_ClampSize (700, 2048) == 512, "non-pot rounds down to power of 2");
	check (PROJ_ClampSize (1024, 256) == 256, "hw_max respected");

	/* 2. Center pixel (0, 0) maps to straight ahead (0, 0, 1) for all 6 modes */
	for (m = 1; m <= PROJ_MAX_MODE; m++)
	{
		check (PROJ_EvalLocalRay (m, 0.0f, 0.0f, 1.3333f, 120.0f, d) == 1 &&
		       nearf (d[0], 0.0f, 1e-5f) && nearf (d[1], 0.0f, 1e-5f) && nearf (d[2], 1.0f, 1e-5f),
		       "center pixel looks straight ahead");
	}

	/* 3. Equirectangular (mode 5): full 360x180 coverage */
	check (PROJ_EvalLocalRay (PROJ_EQUIRECTANGULAR, 0.5f, 0.0f, 1.0f, 120.0f, d) == 1 &&
	       nearf (d[0], 1.0f, 1e-5f) && nearf (d[1], 0.0f, 1e-5f) && nearf (d[2], 0.0f, 1e-5f),
	       "equirectangular u=+0.5 looks +90 right");
	check (PROJ_EvalLocalRay (PROJ_EQUIRECTANGULAR, -0.5f, 0.0f, 1.0f, 120.0f, d) == 1 &&
	       nearf (d[0], -1.0f, 1e-5f) && nearf (d[1], 0.0f, 1e-5f) && nearf (d[2], 0.0f, 1e-5f),
	       "equirectangular u=-0.5 looks -90 left");
	check (PROJ_EvalLocalRay (PROJ_EQUIRECTANGULAR, 1.0f, 0.0f, 1.0f, 120.0f, d) == 1 &&
	       nearf (d[0], 0.0f, 1e-5f) && nearf (d[1], 0.0f, 1e-5f) && nearf (d[2], -1.0f, 1e-5f),
	       "equirectangular u=+1.0 looks 180 behind");
	check (PROJ_EvalLocalRay (PROJ_EQUIRECTANGULAR, 0.0f, 1.0f, 1.0f, 120.0f, d) == 1 &&
	       nearf (d[0], 0.0f, 1e-5f) && nearf (d[1], 1.0f, 1e-5f) && nearf (d[2], 0.0f, 1e-5f),
	       "equirectangular v=+1.0 looks straight up");

	/* 4. Stereographic (mode 1) at ffov 90, |p|=1 -> 90 deg off axis */
	check (PROJ_EvalLocalRay (PROJ_STEREOGRAPHIC, 1.0f, 0.0f, 1.0f, 90.0f, d) == 1 &&
	       nearf (d[0], 1.0f, 1e-5f) && nearf (d[2], 0.0f, 1e-5f),
	       "stereographic edge at ffov=90 is 90 deg off axis");

	/* 5. Fisheye (mode 2) at ffov 180, r=1 -> 90 deg off axis; outside PI -> 0 */
	check (PROJ_EvalLocalRay (PROJ_FISHEYE, 1.0f, 0.0f, 1.0f, 180.0f, d) == 1 &&
	       nearf (d[0], 1.0f, 1e-5f) && nearf (d[2], 0.0f, 1e-5f),
	       "fisheye r=1 at ffov=180 is 90 deg off axis");
	check (PROJ_EvalLocalRay (PROJ_FISHEYE, 1.0f, 1.0f, 1.0f, 360.0f, d) == 0,
	       "fisheye outside PI disc rejected");

	/* 6. LAEA (mode 4) outside sq > 4 disc rejected */
	check (PROJ_EvalLocalRay (PROJ_LAEA, 1.0f, 1.0f, 1.0f, 200.0f, d) == 0,
	       "LAEA outside sq > 4 disc rejected");

	/* 7. Panini (mode 6) vertical lines stay straight (dx=0 -> cx=0) */
	check (PROJ_EvalLocalRay (PROJ_PANINI, 0.0f, 0.5f, 1.0f, 120.0f, d) == 1 &&
	       nearf (d[0], 0.0f, 1e-5f) && d[1] > 0.0f && d[2] > 0.0f,
	       "panini center vertical preserves cx=0");

	/* 8. Local-to-cubemap swizzle matches EnvMap_DynFaceAngles */
	{
		float lf[3] = { 0, 0, 1 };	/* forward -> world +X -> cube +Z */
		float lr[3] = { 1, 0, 0 };	/* right   -> world -Y -> cube +X */
		float lu[3] = { 0, 1, 0 };	/* up      -> world +Z -> cube +Y */
		float lb[3] = { 0, 0, -1 };	/* behind  -> world -X -> cube -Z */
		PROJ_LocalToCubeDir (lf, fwd, right, up, c);
		check (nearf (c[0], 0, 1e-5f) && nearf (c[1], 0, 1e-5f) && nearf (c[2], 1, 1e-5f),
		       "forward maps to cube +Z");
		PROJ_LocalToCubeDir (lr, fwd, right, up, c);
		check (nearf (c[0], 1, 1e-5f) && nearf (c[1], 0, 1e-5f) && nearf (c[2], 0, 1e-5f),
		       "right maps to cube +X");
		PROJ_LocalToCubeDir (lu, fwd, right, up, c);
		check (nearf (c[0], 0, 1e-5f) && nearf (c[1], 1, 1e-5f) && nearf (c[2], 0, 1e-5f),
		       "up maps to cube +Y");
		PROJ_LocalToCubeDir (lb, fwd, right, up, c);
		check (nearf (c[0], 0, 1e-5f) && nearf (c[1], 0, 1e-5f) && nearf (c[2], -1, 1e-5f),
		       "behind maps to cube -Z");
	}

	if (failures)
		return 1;
	printf ("PASS projection_math_test\n");
	return 0;
}
