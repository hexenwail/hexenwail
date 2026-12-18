/*
 * anim_cycle.h -- pick the member of a timed group (sprite group, grouped
 * alias pose or skin) for the current client time.
 *
 * Group intervals are cumulative end times: member i shows while the cycle
 * position is below intervals[i], and the last entry is the cycle length.
 * The classic Quake selector narrowed the clock to float and wrapped it with
 * (int)(time / period), so long sessions lost whole frame intervals, a
 * negative time stuck on member 0 and a fast cycle overflowed the int cast
 * (GitHub #1137).  This wraps in double instead, into [0, period).
 *
 * Header-only and engine-free so engine/tests/anim_cycle_test.c can drive it.
 */
#ifndef H2_ANIM_CYCLE_H
#define H2_ANIM_CYCLE_H

#include <math.h>

/* An exact boundary (position == intervals[i]) selects member i + 1, as the
 * original strict '>' did.  Empty groups, a non-positive or non-finite cycle
 * length and a non-finite time all select member 0.  The bounded loop keeps
 * the result in [0, count) even where -ffast-math folds the isfinite guards,
 * and the loaders' "interval <= 0" checks let a NaN interval through. */
static inline int R_AnimCycleIndex (double time, double syncbase,
				    const float *intervals, int count)
{
	double	full, t;
	int	i;

	if (!intervals || count <= 1)
		return 0;
	full = intervals[count - 1];
	if (!(full > 0) || !isfinite (full))
		return 0;
	t = time + syncbase;
	if (!isfinite (t))
		return 0;
	t = fmod (t, full);
	if (t < 0)
	{
		t += full;
		if (t >= full)	/* a tiny negative remainder rounds up to full */
			t = 0;
	}
	for (i = 0; i < count - 1; i++)
	{
		if (intervals[i] > t)
			break;
	}
	return i;
}

#endif	/* H2_ANIM_CYCLE_H */
