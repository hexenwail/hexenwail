/*
 * step_lerp_test.c -- the r_lerpmove window for step monsters (#1196)
 *
 * Drives CL_StepThinkInterval the way CL_ParseUpdate does: one call per
 * update that shows a think (origin, angles or frame changed), with the
 * update's server time.  The server runs at 72 Hz, so Quake's 0.1 s think
 * lands every 8 ticks and Hexen II's 0.05 s think every 4.
 */

#include <stdio.h>
#include <math.h>

#include "cl_steplerp.h"

#define TICK	(1.0 / 72.0)

static int failures;

static void Check (int ok, const char *what)
{
	if (!ok)
	{
		fprintf(stderr, "step_lerp: FAIL: %s\n", what);
		failures++;
	}
}

static int Near (double a, double b)
{
	return fabs(a - b) < 1e-6;
}

/* Quake's army walk: ai_walk distances per frame, two of them zero. */
static const int army_walk[] = { 1, 1, 1, 1, 2, 3, 4, 4, 2, 2, 2, 1, 0, 1, 1, 1, 3, 3, 3, 3, 2, 1, 1, 1 };
#define NUM_WALK	(int)(sizeof(army_walk) / sizeof(army_walk[0]))

/* The window each moving think is blended over, by the new rule and by the
 * one it replaces (time since the last origin change). */
static void WalkCycle (int ticks_per_think, double expect, const char *what)
{
	double	lastthink = 0, lastmove = 0;
	float	window = STEPLERP_DEFAULT;
	int	i, wide_old = 0;
	char	msg[128];

	for (i = 0; i < 3 * NUM_WALK; i++)
	{
		double msgtime = 10.0 + i * ticks_per_think * TICK;

		/* every think changes the frame, so every think is seen */
		window = CL_StepThinkInterval (&lastthink, window, msgtime);
		if (!army_walk[i % NUM_WALK])
			continue;	/* no origin change: nothing is blended */
		if (i > 0)
		{
			snprintf(msg, sizeof(msg), "%s: think %d blends over one interval", what, i);
			Check(Near(window, expect), msg);
		}
		if (lastmove > 0 && msgtime - lastmove > expect * 1.5)
			wide_old++;
		lastmove = msgtime;
	}
	/* the test is only worth having if the old rule got this wrong */
	snprintf(msg, sizeof(msg), "%s: old rule widened the window after a zero step", what);
	Check(wide_old > 0, msg);
}

int main (void)
{
	double	lastthink = 0;
	float	window;

	/* first think: no measurement, the default */
	window = CL_StepThinkInterval (&lastthink, 0.0f, 5.0);
	Check(Near(window, STEPLERP_DEFAULT), "first think takes the 0.1 s default");
	Check(lastthink == 5.0, "first think is remembered");

	/* Quake's 0.1 s think at 72 Hz, and Hexen II's 0.05 s */
	WalkCycle (8, 8 * TICK, "Quake 0.1 s think");
	WalkCycle (4, 4 * TICK, "Hexen II 0.05 s think");

	/* back from a PVS gap: keep the last real interval */
	lastthink = 1.0;
	window = CL_StepThinkInterval (&lastthink, 0.1111f, 3.0);
	Check(Near(window, 0.1111f), "a 2 s gap keeps the previous interval");
	Check(lastthink == 3.0, "the gap's think still anchors the next one");

	/* a second update with the same server time measures nothing */
	window = CL_StepThinkInterval (&lastthink, 0.1111f, 3.0);
	Check(Near(window, 0.1111f), "a zero gap keeps the previous interval");

	/* a falling monster moves every tick: the window follows */
	window = CL_StepThinkInterval (&lastthink, window, 3.0 + TICK);
	Check(Near(window, TICK), "a per-tick mover gets a one-tick window");

	/* a pain frame mid-interval: the next think measures from it, and the
	 * pain think re-schedules the monster a full interval later */
	lastthink = 4.0;
	window = CL_StepThinkInterval (&lastthink, 0.1f, 4.0 + 3 * TICK);
	window = CL_StepThinkInterval (&lastthink, window, 4.0 + 11 * TICK);
	Check(Near(window, 8 * TICK), "the think after a pain frame gets its own interval");

	/* exactly the 0.5 s cap is a measurement, past it is not */
	lastthink = 6.0;
	window = CL_StepThinkInterval (&lastthink, 0.1f, 6.5);
	Check(Near(window, 0.5), "0.5 s is still measured");
	window = CL_StepThinkInterval (&lastthink, 0.1f, 7.01);
	Check(Near(window, 0.1f), "past 0.5 s is not");

	if (failures)
	{
		fprintf(stderr, "step_lerp: %d failure(s)\n", failures);
		return 1;
	}
	printf("step_lerp: all checks passed\n");
	return 0;
}
