/* SPDX-License-Identifier: GPL-2.0-or-later
 * Target adapter for rust/src/host_tick.rs. Host_Error and Host_EndGame
 * can jump out of any engine operation; never call one from inside Rust. */
#ifndef H2_HOST_SERVERFRAME_H
#define H2_HOST_SERVERFRAME_H

#include "host_tick.h"

enum {
	TICK_BEGIN, TICK_LOCAL_COMMAND, TICK_REMOTE_COMMAND, TICK_FRAME_TIME,
	TICK_CLEAR, TICK_ACCEPT, TICK_SUBSTEP_TIME, TICK_CLIENTS, TICK_KEY_DEST,
	TICK_GATES, TICK_PHYSICS, TICK_FIXTURES, TICK_TRACE, TICK_STATS,
	TICK_SEND, TICK_AUTOSAVE, TICK_DONE, TICK_CANCELLED
};

typedef struct
{
	host_tick_plan_t plan;
	double render;
	float saved, remaining;
	int dedicated, split, action;
} host_schedule_t;

int Host_NextTick (host_schedule_t *schedule, double *frame,
		   int active, int paused, int clients, int result);

#ifdef SERVERONLY
static int Host_DriveTicks (void)
#else
static int Host_DriveTicks (host_tick_plan_t plan)
#endif
{
	host_schedule_t schedule = {0};
	int result = 0;
#ifdef SERVERONLY
	schedule.dedicated = 1;
#else
	schedule.plan = plan;
	schedule.render = host_frametime;
#ifdef FPS_20
	schedule.split = 1;
#endif
#endif
	for (;;)
	{
		int op = Host_NextTick (&schedule, &host_frametime,
					sv.active, sv.paused, svs.maxclients, result);
		result = 0;
		switch (op)
		{
		case TICK_FRAME_TIME:
		case TICK_SUBSTEP_TIME:
			*sv_globals.frametime = host_frametime;
			break;
		case TICK_CLEAR:
			SV_ClearDatagram ();
			break;
		case TICK_ACCEPT:
			SV_CheckForNewClients ();
			break;
		case TICK_CLIENTS:
#ifdef VM_CALLBACKS
			result = SV_TryRunClients ();
#else
			SV_RunClients ();
#endif
			break;
		case TICK_PHYSICS:
#ifdef VM_CALLBACKS
			result = Phys_TryPhysics ();
#else
			SV_Physics ();
#endif
			break;
		case TICK_STATS:
			SV_UpdateQuakeStats ();
			break;
		case TICK_SEND:
			SV_SendClientMessagesQuake ();
			break;
#ifndef SERVERONLY
		case TICK_LOCAL_COMMAND:
		case TICK_REMOTE_COMMAND:
			CL_SendCmd ();
			break;
		case TICK_KEY_DEST:
			result = Key_GetDest () == key_game;
			break;
		case TICK_GATES:
			SV_QuakeTeleportGates ();
			break;
		case TICK_FIXTURES:
			SV_QuakeFixturesFrame ();
			break;
		case TICK_TRACE:
			SV_EntTrace ();
			break;
		case TICK_AUTOSAVE:
			Host_CheckAutosave ();
			break;
#endif
		case TICK_DONE:
			return 0;
		case TICK_CANCELLED:
			return 1;
		}
	}
}

#endif /* H2_HOST_SERVERFRAME_H */
