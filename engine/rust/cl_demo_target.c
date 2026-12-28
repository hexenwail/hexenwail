/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II demo target layout and host abort boundary.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Only C can propagate a recorded host failure after Rust returns.
 */
#include "quakedef.h"
#include <stddef.h>

_Static_assert(MAX_MSGLEN == 32768 && SIGNONS == 4 && ca_connected == 2 && ca_disconnected == 1 && svc_nop == 1,
               "demo state constants");
_Static_assert(key_game == 0 && K_LEFTARROW == 130 && K_RIGHTARROW == 131 &&
               K_CTRL == 133 && K_SHIFT == 134 && svc_disconnect == 2, "demo inputs");

_Static_assert(CMD_LINE_SIZE == 1024 && src_command == 1, "demo commands");

enum { D_RECORD, D_PLAY, D_TIMED, D_STOP_PLAYBACK, D_SEEK, D_ADVANCE, D_POLL, D_DRAIN };

typedef struct {
	int status, result;
	size_t used, expected;
} demo_outcome_t;
extern demo_outcome_t Demo_Run(int entry);

typedef struct { int *count; entity_state2_t *states; } demo_frame_t;
#define DEMO_FRAME(i) { &cl.frames[i].count, cl.frames[i].states }
#define DEMO_TAIL (offsetof(client_state_t, frames) + sizeof(cl.frames))
const struct {
	double *time, *oldtime;
	const double *mtime;
	const vec3_t *angles;
	vec3_t (*views)[2];
	demo_region_t prefix, tail, styles, lights;
	demo_frame_t frames[3];
	size_t state_size;
	scoreboard_t **scores;
	int *maxclients;
	size_t score_size;
	entity_t *entities;
	int *num_entities;
	size_t entity_size;
	float *last_received;
} Demo_Fields = {
	&cl.time, &cl.oldtime, cl.mtime, &cl.viewangles, &cl.mviewangles,
	{ &cl, offsetof(client_state_t, frames) }, { (byte *)&cl + DEMO_TAIL, sizeof(cl) - DEMO_TAIL },
	{ cl_lightstyle, sizeof(cl_lightstyle) }, { cl_dlights, sizeof(cl_dlights) },
	{ DEMO_FRAME(0), DEMO_FRAME(1), DEMO_FRAME(2) }, sizeof(entity_state2_t),
	&cl.scores, &cl.maxclients, sizeof(scoreboard_t), cl_entities, &cl.num_entities, sizeof(entity_t),
	&cl.last_received_message
};
#undef DEMO_FRAME
#undef DEMO_TAIL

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
int CL_DrainMessages(void) { return DemoRun(D_DRAIN); }
void CL_AdvanceTime(void) { DemoRun(D_ADVANCE); }
void CL_StopPlayback(void) { DemoRun(D_STOP_PLAYBACK); }
void CL_Record_f(void) { DemoRun(D_RECORD); }
void CL_PlayDemo_f(void) { DemoRun(D_PLAY); }
void CL_TimeDemo_f(void) { DemoRun(D_TIMED); }
static void CL_DemoSeek_f(void) { DemoRun(D_SEEK); }
void CL_InitDemo(void) { Cmd_AddCommand("demoseek", CL_DemoSeek_f); }
