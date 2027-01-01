/* Standalone math test for gl_skyroom_math.h (GitHub #1304 S1). */
#include <math.h>
#include <stdio.h>
#include "gl_skyroom_math.h"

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
	skyroom_cfg_t	cfg;
	float		vo[3] = { 100.0f, -200.0f, 40.0f };
	float		va[3] = { 10.0f, 45.0f, 0.0f };
	float		oo[3], oa[3];

	/* 1. Parsing valid forms */
	check (SKYROOM_Parse ("1000 -500 250", &cfg) == 1 && cfg.enabled == 1 &&
	       nearf (cfg.origin[0], 1000.0f, 1e-5f) &&
	       nearf (cfg.origin[1], -500.0f, 1e-5f) &&
	       nearf (cfg.origin[2], 250.0f, 1e-5f) &&
	       nearf (cfg.scale, 0.0f, 1e-6f) && nearf (cfg.spin_speed, 0.0f, 1e-6f),
	       "parse 3-component origin");

	check (SKYROOM_Parse ("100 200 300 0.0625", &cfg) == 1 &&
	       nearf (cfg.scale, 0.0625f, 1e-6f),
	       "parse 4-component origin + parallax scale");

	check (SKYROOM_Parse ("100 200 300 0.25 15.0 0 0 1", &cfg) == 1 &&
	       nearf (cfg.scale, 0.25f, 1e-6f) && nearf (cfg.spin_speed, 15.0f, 1e-5f),
	       "parse 8-component FTEQW skyroom spec");

	/* Scale clamps */
	check (SKYROOM_Parse ("0 0 0 -0.5", &cfg) == 1 && nearf (cfg.scale, 0.0f, 1e-6f),
	       "negative scale clamps to 0");
	check (SKYROOM_Parse ("0 0 0 4.0", &cfg) == 1 && nearf (cfg.scale, 1.0f, 1e-6f),
	       "scale > 1 clamps to 1");

	/* Invalid inputs rejected */
	check (SKYROOM_Parse ("", &cfg) == 0 && cfg.enabled == 0, "empty rejected");
	check (SKYROOM_Parse (NULL, &cfg) == 0 && cfg.enabled == 0, "null rejected");
	check (SKYROOM_Parse ("100 200", &cfg) == 0 && cfg.enabled == 0, "2 components rejected");
	check (SKYROOM_Parse ("nan 0 0", &cfg) == 0 && cfg.enabled == 0, "NaN rejected");
	check (SKYROOM_Parse ("inf 0 0", &cfg) == 0 && cfg.enabled == 0, "Inf rejected");
	check (SKYROOM_Parse ("1 2 3 4 5 6 7 8 extra", &cfg) == 0 && cfg.enabled == 0,
	       "excess trailing tokens rejected");

	/* 2. Camera calculation */
	SKYROOM_Parse ("1000 500 200 0.1 10.0", &cfg);
	check (SKYROOM_Camera (&cfg, vo, va, 3.0, oo, oa) == 1 &&
	       nearf (oo[0], 1010.0f, 1e-4f) &&
	       nearf (oo[1], 480.0f, 1e-4f) &&
	       nearf (oo[2], 204.0f, 1e-4f) &&
	       nearf (oa[0], 10.0f, 1e-5f) &&
	       nearf (oa[1], 75.0f, 1e-4f) &&
	       nearf (oa[2], 0.0f, 1e-5f),
	       "camera applies parallax scale and yaw spin");

	/* Zero parallax keeps fixed skyroom origin */
	SKYROOM_Parse ("1000 500 200", &cfg);
	check (SKYROOM_Camera (&cfg, vo, va, 5.0, oo, oa) == 1 &&
	       nearf (oo[0], 1000.0f, 1e-5f) &&
	       nearf (oo[1], 500.0f, 1e-5f) &&
	       nearf (oo[2], 200.0f, 1e-5f) &&
	       nearf (oa[1], 45.0f, 1e-5f),
	       "zero parallax keeps fixed origin and unchanged yaw");

	/* Disabled config returns 0 */
	cfg.enabled = 0;
	check (SKYROOM_Camera (&cfg, vo, va, 0.0, oo, oa) == 0, "disabled config returns 0");

	if (failures)
		return 1;
	printf ("PASS skyroom_math_test\n");
	return 0;
}
