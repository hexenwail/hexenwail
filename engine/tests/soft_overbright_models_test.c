/*
 * Unit test for engine/h2shared/soft_alias_light.h (GitHub #12):
 *   - Soft_ApplyModelOverbright mode <= 0 (vanilla [0, 128] ambient,
 *     ambient + shade <= 192 cap)
 *   - Soft_ApplyModelOverbright mode == 1 (lifted cap, clamped to [0, 255])
 *   - Soft_ApplyModelOverbright mode >= 2 (2x boost, clamped to [0, 255])
 *   - Monotonicity across modes, colormap bounds safety, extreme INT_MIN/INT_MAX
 *     no signed-overflow UB, and NULL pointer safety.
 */
#include <assert.h>
#include <limits.h>
#include <stdio.h>

#include "soft_alias_light.h"

static void check_case (int mode, int in_a, int in_s, int exp_a, int exp_s)
{
	int	a = in_a;
	int	s = in_s;

	Soft_ApplyModelOverbright (mode, &a, &s);
	assert (a == exp_a);
	assert (s == exp_s);
}

static void test_mode_off (void)
{
	/* Mode 0 and negative modes apply the exact vanilla 128/192 cap. */
	check_case (0, 0, 0, 0, 0);
	check_case (0, -50, -10, 0, 0);
	check_case (0, -50, 200, 0, 192);
	check_case (0, 64, 64, 64, 64);
	check_case (0, 128, 64, 128, 64);
	check_case (0, 128, 128, 128, 64);
	check_case (0, 100, 120, 100, 92);
	check_case (0, 160, 160, 128, 64);
	check_case (0, 255, 255, 128, 64);
	check_case (0, 500, 500, 128, 64);
	check_case (-1, 200, 200, 128, 64);
	check_case (INT_MIN, 200, 200, 128, 64);

	/* Extreme signed bounds must not overflow ambient + shade. */
	check_case (0, INT_MAX, INT_MAX, 128, 64);
	check_case (0, INT_MIN, INT_MIN, 0, 0);
	check_case (0, 0, INT_MAX, 0, 192);
	check_case (0, INT_MAX, 0, 128, 0);
}

static void test_mode_on (void)
{
	/* Mode 1 matches mode 0 below the 128/192 cap and lifts it up to 255. */
	check_case (1, 0, 0, 0, 0);
	check_case (1, -50, -10, 0, 0);
	check_case (1, -50, 200, 0, 200);
	check_case (1, 64, 64, 64, 64);
	check_case (1, 128, 64, 128, 64);
	check_case (1, 128, 128, 128, 128);
	check_case (1, 160, 160, 160, 160);
	check_case (1, 200, 180, 200, 180);
	check_case (1, 255, 255, 255, 255);
	check_case (1, 256, 300, 255, 255);
	check_case (1, 500, 500, 255, 255);

	/* Extreme signed bounds clamp cleanly. */
	check_case (1, INT_MAX, INT_MAX, 255, 255);
	check_case (1, INT_MIN, INT_MIN, 0, 0);
}

static void test_mode_full (void)
{
	/* Mode >= 2 doubles ambient and shade, clamped to [0, 255]. */
	check_case (2, 0, 0, 0, 0);
	check_case (2, -50, -10, 0, 0);
	check_case (2, 1, 1, 2, 2);
	check_case (2, 32, 48, 64, 96);
	check_case (2, 64, 64, 128, 128);
	check_case (2, 127, 127, 254, 254);
	check_case (2, 128, 128, 255, 255);
	check_case (2, 127, 128, 254, 255);
	check_case (2, 128, 127, 255, 254);
	check_case (2, 200, 100, 255, 200);
	check_case (2, 255, 255, 255, 255);
	check_case (3, 64, 80, 128, 160);
	check_case (INT_MAX, 64, 80, 128, 160);

	/* Extreme signed bounds must never trigger signed overflow on * 2. */
	check_case (2, INT_MAX, INT_MAX, 255, 255);
	check_case (2, INT_MIN, INT_MIN, 0, 0);
}

static void test_monotonicity_and_colormap_bounds (void)
{
	int	in_a, in_s;

	for (in_a = -64; in_a <= 384; in_a += 7)
	{
		for (in_s = -64; in_s <= 384; in_s += 11)
		{
			int	a0 = in_a, s0 = in_s;
			int	a1 = in_a, s1 = in_s;
			int	a2 = in_a, s2 = in_s;
			int	am[3], sm[3];
			int	m;

			Soft_ApplyModelOverbright (0, &a0, &s0);
			Soft_ApplyModelOverbright (1, &a1, &s1);
			Soft_ApplyModelOverbright (2, &a2, &s2);

			/* Mode 0 vanilla invariants. */
			assert (a0 >= 0 && a0 <= 128);
			assert (s0 >= 0 && a0 + s0 <= 192);

			/* Non-decreasing across modes 0 -> 1 -> 2, bounded in [0, 255]. */
			assert (a0 <= a1 && a1 <= a2 && a2 <= 255);
			assert (s0 <= s1 && s1 <= s2 && s2 <= 255);

			/* Below the vanilla cap, mode 1 equals mode 0 exactly. */
			if (in_a >= 0 && in_a <= 128 && in_s >= 0 && in_a + in_s <= 192)
			{
				assert (a1 == a0 && s1 == s0);
			}

			/* Colormap row index (255 - ambient) * 64 never underflows or wraps. */
			am[0] = a0; am[1] = a1; am[2] = a2;
			sm[0] = s0; sm[1] = s1; sm[2] = s2;
			for (m = 0; m < 3; m++)
			{
				int	r_amb = (255 - am[m]) * 64;
				int	r_shd = sm[m] * 64;
				int	row_unlit = r_amb >> 8;
				int	lit = r_amb - r_shd;
				int	row_lit;

				if (lit < 0)
					lit = 0;
				row_lit = lit >> 8;

				assert (r_amb >= 0 && r_amb <= 255 * 64);
				assert (r_shd >= 0 && r_shd <= 255 * 64);
				assert (row_unlit >= 0 && row_unlit < 64);
				assert (row_lit >= 0 && row_lit < 64);
				assert (row_lit <= row_unlit);
			}
		}
	}
}

static void test_null_safety (void)
{
	int	v = 42;

	Soft_ApplyModelOverbright (0, NULL, &v);
	assert (v == 42);
	Soft_ApplyModelOverbright (1, &v, NULL);
	assert (v == 42);
	Soft_ApplyModelOverbright (2, NULL, NULL);
}

int main (void)
{
	test_mode_off ();
	test_mode_on ();
	test_mode_full ();
	test_monotonicity_and_colormap_bounds ();
	test_null_safety ();
	return 0;
}
