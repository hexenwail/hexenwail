/*
 * waterripple_test.c -- standalone unit tests for waterripple.h (#1304 W3).
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "waterripple.h"

static int failures;

static void check (int cond, const char *msg)
{
	if (!cond)
	{
		fprintf (stderr, "FAIL: %s\n", msg);
		failures++;
	}
}

static void test_world_to_cell (void)
{
	check (WaterRipple_WorldToCell (0.0f, 256.0f) == 0, "0 -> cell 0");
	check (WaterRipple_WorldToCell (128.0f, 256.0f) == 64, "half span -> cell 64");
	check (WaterRipple_WorldToCell (256.0f, 256.0f) == 0, "full span wraps to 0");
	check (WaterRipple_WorldToCell (-2.0f, 256.0f) == 127, "negative wraps to 127");
	check (WaterRipple_WorldToCell (-128.0f, 256.0f) == 64, "-half span -> cell 64");
	check (WaterRipple_WorldToCell (1024.0f + 4.0f, 256.0f) == 2, "multi-tile wrap");
	check (WaterRipple_WorldToCell (10.0f, 0.0f) == 0, "zero span safe");
}

static void test_clamps_and_nan (void)
{
	float nan_v = 0.0f / 0.0f;

	check (WaterRipple_ClampStrength (0.0f) == 0.0f, "strength 0 stays 0");
	check (WaterRipple_ClampStrength (-2.0f) == 0.0f, "negative strength clamps to 0");
	check (WaterRipple_ClampStrength (10.0f) == 4.0f, "huge strength clamps to 4");
	check (WaterRipple_ClampStrength (nan_v) == 0.0f, "NaN strength clamps to 0");

	check (WaterRipple_ClampDamping (0.975f) > 0.974f && WaterRipple_ClampDamping (0.975f) < 0.976f,
	       "default damping preserved");
	check (WaterRipple_ClampDamping (0.1f) >= 0.85f, "low damping clamped to 0.85");
	check (WaterRipple_ClampDamping (1.5f) <= 0.995f, "high damping clamped to 0.995");
	check (WaterRipple_ClampDamping (nan_v) >= 0.85f, "NaN damping safe");
}

static void test_neutral_encode (void)
{
	static waterripple_sim_t sim;
	static unsigned char rgba[WATERRIPPLE_CELLS * 4];
	int i, ok = 1;

	WaterRipple_Reset (&sim);
	WaterRipple_EncodeRGBA8 (&sim, rgba, 1.5f);
	for (i = 0; i < WATERRIPPLE_CELLS; i++)
	{
		if (rgba[i * 4 + 0] != 128 || rgba[i * 4 + 1] != 128 ||
		    rgba[i * 4 + 2] != 128 || rgba[i * 4 + 3] != 255)
		{
			ok = 0;
			break;
		}
	}
	check (ok, "flat heightfield encodes to exact (128,128,128,255) everywhere");
}

static void test_drop_symmetry_and_propagation (void)
{
	static waterripple_sim_t sim;
	static unsigned char rgba[WATERRIPPLE_CELLS * 4];
	const float *cur;
	int s, cx = 64, cy = 64;
	float h_center, h_ring;

	WaterRipple_Reset (&sim);
	check (!sim.active, "fresh sim starts inactive");
	check (WaterRipple_Advance (&sim, 0.1f, 0.975f) == 0, "inactive sim does 0 steps");

	/* Drop at center (128, 128) -> cell (64, 64) */
	WaterRipple_Drop (&sim, 128.0f, 128.0f, 4.0f, 0.9f);
	check (sim.active == 1 && sim.drops == 1, "drop wakes sim and increments counter");

	cur = sim.h[sim.cur];
	check (cur[cy * WATERRIPPLE_SIZE + cx] > 0.85f, "center peak matches drop strength");
	check (fabsf (cur[cy * WATERRIPPLE_SIZE + (cx + 2)] - cur[cy * WATERRIPPLE_SIZE + (cx - 2)]) < 1e-6f,
	       "drop is X-symmetric");
	check (fabsf (cur[(cy + 2) * WATERRIPPLE_SIZE + cx] - cur[(cy - 2) * WATERRIPPLE_SIZE + cx]) < 1e-6f,
	       "drop is Y-symmetric");

	/* Paused frame (dt == 0) and NaN advance 0 steps */
	check (WaterRipple_Advance (&sim, 0.0f, 0.975f) == 0, "dt == 0 advances 0 steps");
	check (WaterRipple_Advance (&sim, 0.0f / 0.0f, 0.975f) == 0, "NaN dt advances 0 steps");

	/* Huge dt clamped to WATERRIPPLE_MAX_STEPS */
	check (WaterRipple_Advance (&sim, 5.0f, 0.975f) == WATERRIPPLE_MAX_STEPS,
	       "large dt capped at WATERRIPPLE_MAX_STEPS");

	/* Step outward 12 times: energy spreads into an expanding ring */
	for (s = 0; s < 12; s++)
		WaterRipple_StepOnce (&sim, 0.975f);

	cur = sim.h[sim.cur];
	h_center = cur[cy * WATERRIPPLE_SIZE + cx];
	h_ring = cur[cy * WATERRIPPLE_SIZE + (cx + 12)];
	check (fabsf (cur[cy * WATERRIPPLE_SIZE + (cx + 10)] - cur[cy * WATERRIPPLE_SIZE + (cx - 10)]) < 1e-5f,
	       "propagated ring keeps X symmetry");
	check (fabsf (cur[(cy + 10) * WATERRIPPLE_SIZE + cx] - cur[(cy - 10) * WATERRIPPLE_SIZE + cx]) < 1e-5f,
	       "propagated ring keeps Y symmetry");
	check (fabsf (h_ring) > 1e-3f || fabsf (h_center) > 1e-3f, "wave energy remains live after 16 steps");

	/* Encode produces non-neutral slopes on the wave ring */
	WaterRipple_EncodeRGBA8 (&sim, rgba, 1.5f);
	{
		int non_neutral = 0;
		int i;
		for (i = 0; i < WATERRIPPLE_CELLS; i++)
		{
			if (rgba[i * 4 + 0] != 128 || rgba[i * 4 + 1] != 128)
				non_neutral++;
		}
		check (non_neutral > 20, "encoded gradient map has non-neutral ring texels");
	}
}

static void test_toroidal_seam_and_sleep (void)
{
	static waterripple_sim_t sim;
	int s;

	WaterRipple_Reset (&sim);
	/* Drop right on tile seam (0, 0) */
	WaterRipple_Drop (&sim, 0.0f, 0.0f, 3.0f, 0.8f);
	check (sim.h[sim.cur][0] > 0.7f, "seam drop hits (0,0)");
	check (sim.h[sim.cur][WATERRIPPLE_SIZE - 1] > 0.1f, "seam drop wraps to x=127");
	check (sim.h[sim.cur][(WATERRIPPLE_SIZE - 1) * WATERRIPPLE_SIZE] > 0.1f,
	       "seam drop wraps to y=127");

	/* Step with stronger damping until sim goes to sleep */
	for (s = 0; s < 400 && sim.active; s++)
		WaterRipple_StepOnce (&sim, 0.90f);
	check (!sim.active, "damped wave decays to inactive sleep state");
}

int main (void)
{
	test_world_to_cell ();
	test_clamps_and_nan ();
	test_neutral_encode ();
	test_drop_symmetry_and_propagation ();
	test_toroidal_seam_and_sleep ();

	if (failures)
	{
		fprintf (stderr, "waterripple_test: %d failure(s)\n", failures);
		return 1;
	}
	printf ("waterripple_test: all ripple simulation tests passed\n");
	return 0;
}
