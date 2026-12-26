/* SPDX-License-Identifier: GPL-2.0-or-later
 * Extended #294 traces. Use hexadecimal floats for exact component state,
 * including frames which did not run a tick or stopped in a callback. */
static double now;
#ifndef SERVERONLY
static double last, accum, remainder;
#endif

static void Clock (float delta, float fixed, float scale, float rate,
		   float maxfps, int timedemo, int vsync)
{
	int accepted, cancelled = 0;
#ifdef SERVERONLY
	/* h2ded's caller supplies elapsed time. sys_ticrate paces that caller;
	 * it is not a physics interval or a second accumulator. */
	printf("h2ded sys_ticrate=%a", 1.0 / rate);
	accepted = Host_FilterTime (&now, NULL, &host_frametime, delta,
				    fixed, scale, maxfps, timedemo, vsync);
	if (accepted)
		cancelled = Host_DriveTicks ();
#else
	double interval = Host_PhysInterval (rate);
	printf("listen sv_physfps=%a interval=%a", rate, interval);
	accepted = Host_FilterTime (&now, &last, &host_frametime, delta,
				    fixed, scale, maxfps, timedemo, vsync);
	if (accepted)
	{
		host_tick_plan_t plan = Host_PlanTicks (&accum, host_frametime,
							 interval, fixed > 0, &remainder);
		printf(" ticks=%d step=%a", plan.ticks, plan.step);
		cancelled = Host_DriveTicks (plan);
	}
	printf(" last=%a accum=%a predict=%a", last, accum, remainder);
#endif
	printf(" delta=%a fixed=%a scale=%a accepted=%d now=%a host=%a qc=%a active=%d paused=%d cancelled=%d\n",
	       delta, fixed, scale, accepted, now, host_frametime, qc_time,
	       sv.active, sv.paused, cancelled);
#ifdef VM_CALLBACKS
	if (cancelled != !!failure)
		exit(1);
	if (cancelled)
		VM_CheckDisposition (failure == 'R' ? "client command" : "physics");
#endif
}

static void ClockTraces (void)
{
	int i;
#ifdef SERVERONLY
	const float rate = 20;
#else
	const float rate = 72;
#endif
	expected = NULL;
	sv.active = svs.maxclients = 1;
	sv.paused = toggle_pause = in_menu = 0;
	qc_time = host_frametime = -1;
	Clock (0.0002f, 0, 0, rate, 72, 0, 1);
	Clock (0.002f, 0, 0, rate, 72, 0, 1);
	Clock (0.002f, 0, 0, rate, 72, 1, 1);
	Clock (0.002f, 0, 0, rate, 72, 0, 0);
	for (i = 0; i < 120; i++)
		Clock (1.0f / (i % 2 ? 60 : 144), 0, 0, rate, 0, 0, 1);
	Clock (0.5f, 0, 3, rate, 0, 0, 0);
	Clock (0.01f, 0.01f, 0.25f, rate, 0, 0, 0);
	Clock (0.03f, 0.25f, 1.5f, rate, 0, 0, 0);
	Clock (0.05f, 1.25f, 0, rate, 0, 0, 0);
	sv.active = 0;
	Clock (0.05f, 0, 0, rate, 0, 0, 0);
	sv.active = 1;
#ifndef SERVERONLY
	Clock (0.1f, 0, 0, 1, 0, 0, 0);
	Clock (0.1f, 0, 0, 999, 0, 0, 0);
	/* Above 72 Hz but below 100 Hz: the alternate loop must not run
	 * physics even though an ordinary listen tick does. */
	Clock (0.025f, 0, 0, 80, 0, 0, 0);
	Clock (0.05f, 0, 0, 59.94f, 0, 0, 0);
	disconnect_on_command = 1;
	Clock (0.05f, 0, 0, rate, 0, 0, 0);
	disconnect_on_command = 0;
	sv.active = 1;
	disconnect_on_send = 1;
	Clock (0.05f, 0, 0, rate, 0, 0, 0);
	disconnect_on_send = 0;
	sv.active = 1;
	/* Simulate a command enabling fixed steps after filtering. */
	{
		host_tick_plan_t plan = Host_PlanTicks (&accum, 0, 1.0 / rate, 1, &remainder);
		printf("sv_physfps=%a zero ticks=%d step=%a accum=%a predict=%a\n",
		       rate, plan.ticks, plan.step, accum, remainder);
	}
#ifdef VM_CALLBACKS
	/* Interrupt the second operation: a later tick in normal mode and
	 * the second inner substep with FPS_20. No trailing send or catch-up. */
	for (i = 0; i < 2; i++)
	{
		failure = i ? 'P' : 'R';
		fail_after = 1;
		Clock (0.05f, 0.25f, 0, rate, 0, 0, 0);
		failure = 0;
		Clock (0.05f, 0, 0, rate, 0, 0, 0);
	}
#endif
#endif
}
