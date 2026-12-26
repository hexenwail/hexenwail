/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II host clocks and tick planner (rust/src/host_tick.rs). */
#ifndef H2_HOST_TICK_H
#define H2_HOST_TICK_H

typedef struct
{
	int	ticks;
	double	step;
} host_tick_plan_t;

int Host_FilterTime (double *realtime, double *last_render, double *frame,
		     float delta, float fixed, float scale, float maxfps,
		     int timedemo, int vsync);
double Host_PhysInterval (float physfps);
host_tick_plan_t Host_PlanTicks (double *accum, double frametime,
				 double interval, int fixed, double *remainder);

#endif /* H2_HOST_TICK_H */
