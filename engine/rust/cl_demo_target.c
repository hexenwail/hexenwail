/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II demo target layout and host abort boundary.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Only C can propagate a recorded host failure after Rust returns.
 */
#include "quakedef.h"
#include "cl_muzzle.h"
#include <stddef.h>

_Static_assert(MAX_MSGLEN == 32768 && SIGNONS == 4 && ca_connected == 2 && ca_disconnected == 1 && svc_nop == 1,
               "demo state constants");
_Static_assert(key_game == 0 && K_LEFTARROW == 130 && K_RIGHTARROW == 131 &&
               K_CTRL == 133 && K_SHIFT == 134 && svc_disconnect == 2, "demo inputs");

_Static_assert(CMD_LINE_SIZE == 1024 && src_command == 1, "demo commands");

enum { D_STOP, D_RECORD, D_PLAY, D_TIMED, D_STOP_PLAYBACK, D_SEEK, D_ADVANCE, D_POLL };

typedef struct {
	int status, result;
	size_t used, expected;
} demo_outcome_t;
extern demo_outcome_t Demo_Run(int entry);

const struct {
	double *time, *oldtime;
	const double *mtime;
	const vec3_t *angles;
	vec3_t (*views)[2];
} Demo_Fields = { &cl.time, &cl.oldtime, cl.mtime, &cl.viewangles, &cl.mviewangles };

/* The state image is private to this target and this level, never on disk.
 * A single field list keeps capture and restore in lockstep. Counts precede
 * the live ranges they size, including each of the three delta bases. */
void DemoSnapshot(demostate_t *save, const byte **cur)
{
	const size_t before = offsetof(client_state_t, frames);
	const size_t after = before + sizeof(cl.frames);
	int i;
#define FIELD(p, n) do { if (save) DemoState_Put(save, p, n); else DemoState_Get(cur, p, n); } while (0)
	FIELD(&cl, before);
	for (i = 0; i < 3; i++) {
		FIELD(&cl.frames[i].count, sizeof(cl.frames[i].count));
		FIELD(cl.frames[i].states, cl.frames[i].count * sizeof(entity_state2_t));
	}
	FIELD((byte *)&cl + after, sizeof(cl) - after);
	if (cl.scores && cl.maxclients > 0)
		FIELD(cl.scores, cl.maxclients * sizeof(scoreboard_t));
	FIELD(cl_entities, cl.num_entities * sizeof(entity_t));
	FIELD(cl_lightstyle, sizeof(cl_lightstyle));
	FIELD(cl_dlights, sizeof(cl_dlights));
#undef FIELD
	if (save) {
		CL_TEnts_SaveState(save);
		CL_Effects_SaveState(save);
		CL_Muzzle_SaveState(save);
		V_SaveState(save);
	} else {
		CL_TEnts_RestoreState(cur);
		CL_Effects_RestoreState(cur);
		CL_Muzzle_RestoreState(cur);
		V_RestoreState(cur);
	}
}

/* The caller can unwind a host frame or terminate only after Rust returns. */
static int DemoRun(int entry)
{
	demo_outcome_t out = Demo_Run(entry);
	switch (out.status) {
	case 0: return out.result;
	case 1: Host_Propagate(1); return 0;
	case 2: Sys_Error("Demo message > MAX_MSGLEN");
	case 3: Sys_Error("DemoKey_Decode: out of memory");
	case 4: Sys_Error("DemoKey_Decode: corrupt keyframe");
	case 5: Sys_Error("DemoKey_Decode: keyframe decoded to %lu of %lu bytes",
	                  (unsigned long)out.used, (unsigned long)out.expected);
	case 6: Sys_Error("CL_DemoKey_Restore: keyframe read %lu of %lu bytes",
	                  (unsigned long)out.used, (unsigned long)out.expected);
	default: Sys_Error("Invalid demo outcome");
	}
}

int CL_GetMessage(void) { return DemoRun(D_POLL); }
void CL_AdvanceTime(void) { DemoRun(D_ADVANCE); }
void CL_StopPlayback(void) { DemoRun(D_STOP_PLAYBACK); }
void CL_Stop_f(void) { DemoRun(D_STOP); }
void CL_Record_f(void) { DemoRun(D_RECORD); }
void CL_PlayDemo_f(void) { DemoRun(D_PLAY); }
void CL_TimeDemo_f(void) { DemoRun(D_TIMED); }
static void CL_DemoSeek_f(void) { DemoRun(D_SEEK); }
void CL_InitDemo(void) { Cmd_AddCommand("demoseek", CL_DemoSeek_f); }
