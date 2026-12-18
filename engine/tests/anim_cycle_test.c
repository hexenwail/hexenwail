/* Group animation selection at long, negative and fast-cycle times (#1137).
 * Build with -DANIM_CYCLE_LEGACY to run the same checks against the classic
 * Quake float/int selector this replaced; that build must fail. */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include "anim_cycle.h"

/* Report every failing check, so the legacy build lists what it gets wrong. */
static int failures;
#define CHECK(x) ((x) ? (void)0 : (void)(failures++, \
	fprintf (stderr, "%s:%d: CHECK (%s) failed\n", __FILE__, __LINE__, #x)))

#ifdef ANIM_CYCLE_LEGACY
static int Select (double clock, float syncbase, const float *intervals, int count)
{
	float	fullinterval = intervals[count - 1], targettime, time;
	int	i;

	time = clock + syncbase;
	targettime = time - ((int)(time / fullinterval)) * fullinterval;
	for (i = 0; i < count - 1; i++)
	{
		if (intervals[i] > targettime)
			break;
	}
	return i;
}
#else
#define Select R_AnimCycleIndex
#endif

/* Exactly representable, so boundaries are exact: member 0 is [0, 1/8),
 * member 1 [1/8, 1/4), member 2 [1/4, 1/2). */
static const float three[] = {0.125f, 0.25f, 0.5f};

static void CheckBoundaries (void)
{
	CHECK (Select (0, 0, three, 3) == 0);
	CHECK (Select (0.124, 0, three, 3) == 0);
	CHECK (Select (0.125, 0, three, 3) == 1);	/* exact boundary: next */
	CHECK (Select (0.25, 0, three, 3) == 2);
	CHECK (Select (0.4999, 0, three, 3) == 2);
	CHECK (Select (0.5, 0, three, 3) == 0);	/* full period wraps */
	CHECK (Select (7.375, 0, three, 3) == 2);
}

static void CheckSyncbase (void)
{
	CHECK (Select (0.1, 0.05f, three, 3) == 1);
	CHECK (Select (0.25, 0.25f, three, 3) == 0);
	CHECK (Select (0, 0.875f, three, 3) == 2);
}

static void CheckLongTimes (void)
{
	/* A float clock is 1/16 s coarse at 1e6 s and 64 s at 1e9 s. */
	CHECK (Select (1e6 + 0.24, 0, three, 3) == 1);
	CHECK (Select (1e6 + 0.13, 0, three, 3) == 1);
	CHECK (Select (1e9 + 0.2, 0, three, 3) == 1);
	CHECK (Select (1e9 + 0.3, 0, three, 3) == 2);
	CHECK (Select (1e9 + 0.1, 0.05f, three, 3) == 1);
}

static void CheckFastCycle (void)
{
	/* 2^-9 s cycle: at 2^22 s, time / period is 2^31, past INT_MAX. */
	static const float fast[] = {1.0f / 1024, 1.0f / 512};
	double t = 4194304.0;
	CHECK (t / fast[1] > (double)INT_MAX);
	CHECK (Select (t, 0, fast, 2) == 0);
	CHECK (Select (t + 0.001, 0, fast, 2) == 1);
	CHECK (Select (t * 1000 + 0.0003, 0, fast, 2) == 0);
	CHECK (Select (t * 1000 + 0.0012, 0, fast, 2) == 1);
}

static void CheckNegative (void)
{
	/* Negative times cycle backwards through the same pattern. */
	CHECK (Select (-0.1, 0, three, 3) == 2);
	CHECK (Select (-0.3, 0, three, 3) == 1);
	CHECK (Select (-0.375, 0, three, 3) == 1);	/* lands on 1/8 exactly */
	CHECK (Select (-0.4, 0, three, 3) == 0);
	CHECK (Select (-0.5, 0, three, 3) == 0);
	CHECK (Select (0.1, -0.2f, three, 3) == 2);
	CHECK (Select (-1e9 - 0.1, 0, three, 3) == 2);
}

static void CheckDegenerate (void)
{
	static const float zero[] = {0, 0}, negative[] = {-1, -0.5f};
	static const float single[] = {0.1f};

	CHECK (R_AnimCycleIndex (5, 0, NULL, 3) == 0);
	CHECK (R_AnimCycleIndex (5, 0, three, 0) == 0);
	CHECK (R_AnimCycleIndex (5, 0, three, -4) == 0);
	CHECK (R_AnimCycleIndex (5, 0, single, 1) == 0);
	CHECK (R_AnimCycleIndex (5, 0, zero, 2) == 0);
	CHECK (R_AnimCycleIndex (5, 0, negative, 2) == 0);
#ifndef __FAST_MATH__	/* -ffast-math makes non-finite values undefined */
	{
		static const float nan_end[] = {0.1f, NAN}, inf_end[] = {0.1f, INFINITY};
		CHECK (R_AnimCycleIndex (5, 0, nan_end, 2) == 0);
		CHECK (R_AnimCycleIndex (5, 0, inf_end, 2) == 0);
		CHECK (R_AnimCycleIndex (NAN, 0, three, 3) == 0);
		CHECK (R_AnimCycleIndex (INFINITY, 0, three, 3) == 0);
		CHECK (R_AnimCycleIndex (-INFINITY, 0, three, 3) == 0);
		CHECK (R_AnimCycleIndex (5, NAN, three, 3) == 0);
	}
#endif
	/* A remainder too small to survive t + full stays in range. */
	CHECK (R_AnimCycleIndex (-1e-300, 0, three, 3) == 0);
}

static void CheckAgainstFloor (void)
{
	/* Every result is in range and matches a floor-based reference. */
	static const float uneven[] = {0.1f, 0.35f, 0.4f, 0.9f};
	int k;

	for (k = -200000; k <= 200000; k++)
	{
		double t = k * 0.0037 + 1e7 * (k % 3);
		double full = uneven[3];
		double pos = t - floor (t / full) * full;
		int expect = 0, got = R_AnimCycleIndex (t, 0, uneven, 4);

		while (expect < 3 && uneven[expect] <= pos)
			expect++;
		CHECK (got >= 0 && got < 4);
		/* floor and fmod can differ by one ulp right at a boundary */
		if (got != expect)
			CHECK (fabs (pos - uneven[got < expect ? got : expect]) < 1e-6
				|| fabs (pos - full) < 1e-6 || pos < 1e-6);
	}
}

int main (void)
{
	CheckBoundaries ();
	CheckSyncbase ();
	CheckLongTimes ();
	CheckFastCycle ();
	CheckNegative ();
	CheckDegenerate ();
	CheckAgainstFloor ();
	if (failures)
	{
		fprintf (stderr, "anim_cycle_test: %d failed\n", failures);
		return 1;
	}
	puts ("anim_cycle_test: ok");
	return 0;
}
