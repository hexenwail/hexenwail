/* Standalone math test for gl_sunshafts_math.h (GitHub #1304 P2). */
#include <math.h>
#include <stdio.h>
#include "gl_sunshafts_math.h"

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
	float	inf_v = 1.0f / 0.0f;
	float	v[3], uv[2], fade;
	float	view_full[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	float	view_sub[4]  = { 0.1f, 0.2f, 0.9f, 0.8f };
	/* Identity modelview: GL eye space where forward = (0, 0, -1), right = (1, 0, 0), up = (0, 1, 0). */
	float	mv_id[16] = {
		1, 0, 0, 0,
		0, 1, 0, 0,
		0, 0, 1, 0,
		0, 0, 0, 1
	};

	/* 1. Cvar clamps & NaN/Inf safety */
	check (nearf (SUNSHAFTS_ClampIntensity (-1.0f), 0.0f, 1e-6f), "intensity negative -> 0");
	check (nearf (SUNSHAFTS_ClampIntensity (nan_v), 0.0f, 1e-6f), "intensity NaN -> 0");
	check (nearf (SUNSHAFTS_ClampIntensity (inf_v), 0.0f, 1e-6f), "intensity Inf -> 0");
	check (nearf (SUNSHAFTS_ClampIntensity (9.0f), 4.0f, 1e-6f), "intensity capped at 4");
	check (nearf (SUNSHAFTS_ClampIntensity (0.75f), 0.75f, 1e-6f), "intensity pass-through");

	check (nearf (SUNSHAFTS_ClampDecay (0.1f), 0.70f, 1e-6f), "decay lower clamp");
	check (nearf (SUNSHAFTS_ClampDecay (1.0f), 0.995f, 1e-6f), "decay upper clamp");
	check (nearf (SUNSHAFTS_ClampDecay (nan_v), SUNSHAFTS_DEFAULT_DECAY, 1e-6f), "decay NaN default");

	check (nearf (SUNSHAFTS_ClampDensity (0.0f), 0.10f, 1e-6f), "density lower clamp");
	check (nearf (SUNSHAFTS_ClampDensity (5.0f), 1.50f, 1e-6f), "density upper clamp");
	check (nearf (SUNSHAFTS_ClampDensity (nan_v), SUNSHAFTS_DEFAULT_DENSITY, 1e-6f), "density NaN default");

	check (nearf (SUNSHAFTS_ClampWeight (-2.0f), 0.01f, 1e-6f), "weight lower clamp");
	check (nearf (SUNSHAFTS_ClampWeight (3.0f), 1.0f, 1e-6f), "weight upper clamp");
	check (nearf (SUNSHAFTS_ClampWeight (nan_v), SUNSHAFTS_DEFAULT_WEIGHT, 1e-6f), "weight NaN default");

	check (SUNSHAFTS_ClampSamples (0) == SUNSHAFTS_MIN_SAMPLES, "samples lower clamp");
	check (SUNSHAFTS_ClampSamples (999) == SUNSHAFTS_MAX_SAMPLES, "samples upper clamp");
	check (SUNSHAFTS_ClampSamples (48) == 48, "samples pass-through");

	/* 2. Parsing and normalization */
	check (SUNSHAFTS_ParseVec3 ("0.2 0.5 0.8", v) == 1 &&
	       nearf (v[0], 0.2f, 1e-6f) && nearf (v[1], 0.5f, 1e-6f) && nearf (v[2], 0.8f, 1e-6f),
	       "ParseVec3 valid");
	check (SUNSHAFTS_ParseVec3 ("", v) == 0, "ParseVec3 empty");
	check (SUNSHAFTS_ParseVec3 (NULL, v) == 0, "ParseVec3 null");
	check (SUNSHAFTS_ParseVec3 ("1 2", v) == 0, "ParseVec3 truncated");
	check (SUNSHAFTS_ParseVec3 ("1 2 3 junk", v) == 0, "ParseVec3 trailing junk");
	check (SUNSHAFTS_ParseVec3 ("nan 1 2", v) == 0, "ParseVec3 NaN rejected");

	{
		float zero[3] = { 0, 0, 0 };
		float raw[3] = { 3, 4, 0 };
		check (SUNSHAFTS_NormalizeDir (zero, v) == 0, "NormalizeDir zero rejected");
		check (SUNSHAFTS_NormalizeDir (raw, v) == 1 &&
		       nearf (v[0], 0.6f, 1e-5f) && nearf (v[1], 0.8f, 1e-5f) && nearf (v[2], 0.0f, 1e-5f),
		       "NormalizeDir unit");
	}
	{
		float c255[3] = { 255.0f, 127.5f, 0.0f };
		float c01[3]  = { 0.8f, 0.4f, 0.2f };
		float czero[3] = { 0.0f, -1.0f, 0.0f };
		check (SUNSHAFTS_NormalizeColor (c255, v) == 1 &&
		       nearf (v[0], 1.0f, 1e-5f) && nearf (v[1], 0.5f, 1e-5f) && nearf (v[2], 0.0f, 1e-5f),
		       "NormalizeColor scales >1 to max=1");
		check (SUNSHAFTS_NormalizeColor (c01, v) == 1 &&
		       nearf (v[0], 0.8f, 1e-5f) && nearf (v[1], 0.4f, 1e-5f) && nearf (v[2], 0.2f, 1e-5f),
		       "NormalizeColor preserves [0..1]");
		check (SUNSHAFTS_NormalizeColor (czero, v) == 0, "NormalizeColor rejects black/negative");
	}

	/* 3. Sun projection */
	{
		/* Straight ahead in eye space: (0, 0, -1) -> center (0.5, 0.5), fade == 1 */
		float ahead[3] = { 0.0f, 0.0f, -1.0f };
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, ahead, view_full, uv, &fade) == 1 &&
		       nearf (uv[0], 0.5f, 1e-5f) && nearf (uv[1], 0.5f, 1e-5f) && nearf (fade, 1.0f, 1e-5f),
		       "sun dead ahead projects to center with fade 1");

		/* Sub-rect mapping */
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, ahead, view_sub, uv, &fade) == 1 &&
		       nearf (uv[0], 0.5f, 1e-5f) && nearf (uv[1], 0.5f, 1e-5f),
		       "sun center in symmetric sub-rect");

		/* Upper-right 45 deg: (1, 1, -1) with p00=p11=1 -> ndc (1, 1) -> uv (1, 1) */
		float ur[3] = { 1.0f, 1.0f, -1.0f };
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, ur, view_full, uv, &fade) == 1 &&
		       nearf (uv[0], 1.0f, 1e-5f) && nearf (uv[1], 1.0f, 1e-5f) && fade > 0.99f,
		       "sun at upper-right corner maps to (1, 1)");
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, ur, view_sub, uv, &fade) == 1 &&
		       nearf (uv[0], 0.9f, 1e-5f) && nearf (uv[1], 0.8f, 1e-5f),
		       "sun at upper-right corner maps to sub-rect (x1, y1)");

		/* Behind camera: (0, 0, +1) -> rejected, fade 0 */
		float behind[3] = { 0.0f, 0.0f, 1.0f };
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, behind, view_full, uv, &fade) == 0 &&
		       fade == 0.0f,
		       "sun behind camera rejected");

		/* Far off-screen: (10, 0, -1) -> offscreen distance > 0.85 -> rejected */
		float far_side[3] = { 10.0f, 0.0f, -1.0f };
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, far_side, view_full, uv, &fade) == 0 &&
		       fade == 0.0f,
		       "sun far off-screen fades to 0 and rejects");

		/* Slightly off-screen fades smoothly between 0 and 1 */
		float near_side[3] = { 1.5f, 0.0f, -1.0f };
		check (SUNSHAFTS_ProjectSun (mv_id, 1.0f, 1.0f, near_side, view_full, uv, &fade) == 1 &&
		       fade > 0.0f && fade < 1.0f,
		       "sun slightly off-screen fades smoothly");

		/* Invalid projection rejected */
		check (SUNSHAFTS_ProjectSun (mv_id, 0.0f, 1.0f, ahead, view_full, uv, &fade) == 0,
		       "zero p00 rejected");
	}

	if (failures)
		return 1;
	printf ("PASS sunshafts_math_test\n");
	return 0;
}
