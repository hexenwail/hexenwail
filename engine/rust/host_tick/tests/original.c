/* SPDX-License-Identifier: GPL-2.0-or-later
 * Clock and tick-loop excerpts from hexen2/{,server/}host.c. The harness
 * passes cvar samples instead of globals and observes cancellation in place
 * of Host_Propagate. original_frame.h and original_plan.h are unchanged.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 */
#include "original_frame.h"

static int Host_FilterTime (double *realtime, double *oldrealtime, double *frame,
			    float time, float fixed, float scale, float maxfps,
			    int timedemo, int vsync)
{
	*realtime += time;
#ifdef SERVERONLY
	(void)oldrealtime;
	(void)maxfps;
	(void)timedemo;
	(void)vsync;
	if (fixed > 0)
		*frame = fixed;
	else
	{
		*frame = time;
		if (*frame > 0.05)
			*frame = 0.05;
		else if (*frame < 0.001)
			*frame = 0.001;
	}
#else
	if (*realtime - *oldrealtime < 0.001)
		return 0;
	if (!timedemo && maxfps > 0 && vsync != 0 &&
	    *realtime - *oldrealtime < 1.0/maxfps)
		return 0;
	*frame = *realtime - *oldrealtime;
	*oldrealtime = *realtime;
	if (fixed > 0)
		*frame = fixed;
	else if (*frame > 0.1)
		*frame = 0.1;
#endif
	if (scale > 0)
		*frame *= scale;
	return 1;
}

#ifndef SERVERONLY
#define Host_PlanTicks Original_PlanTicks
#include "original_plan.h"
#undef Host_PlanTicks

static double Host_PhysInterval (float rate)
{
	return 1.0 / (rate < 10.0 ? 10.0 : (rate > 250.0 ? 250.0 : rate));
}

static host_tick_plan_t Host_PlanTicks (double *accum, double frame, double interval,
					int fixed, double *remainder)
{
	host_tick_plan_t plan = Original_PlanTicks (accum, frame, interval, fixed);
	*remainder = fixed ? 0 : *accum;
	return plan;
}

static int Host_DriveTicks (host_tick_plan_t plan)
{
	double render_frametime = host_frametime;
	int tick;
	for (tick = 0; tick < plan.ticks; tick++)
	{
		host_frametime = plan.step;
		if (sv.active)
			CL_SendCmd ();
		if (sv.active)
		{
#ifdef VM_CALLBACKS
			if (Host_TryServerFrame ())
				return 1;
#else
			Host_ServerFrame ();
#endif
		}
		if (!sv.active)
			CL_SendCmd ();
	}
	host_frametime = render_frametime;
	return 0;
}
#else
static int Host_DriveTicks (void)
{
	if (sv.active)
	{
#ifdef VM_CALLBACKS
		return Host_TryServerFrame ();
#else
		Host_ServerFrame ();
#endif
	}
	return 0;
}
#endif
