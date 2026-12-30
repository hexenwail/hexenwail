/* SPDX-License-Identifier: GPL-2.0-or-later
 * Demo and render-frame exits for the listen host.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Only C can propagate a recorded host failure after Rust returns.
 */
_Static_assert(MAX_MSGLEN == 32768 && SIGNONS == 4 && ca_connected == 2 && ca_disconnected == 1 && svc_nop == 1,
               "demo state constants");
_Static_assert(key_game == 0 && K_LEFTARROW == 130 && K_RIGHTARROW == 131 &&
               K_CTRL == 133 && K_SHIFT == 134 && svc_disconnect == 2, "demo inputs");

_Static_assert(CMD_LINE_SIZE == 1024 && src_command == 1, "demo commands");

typedef struct {
	int result, cancelled;
	const char *fatal;
} demo_outcome_t;

extern demo_outcome_t Demo_Poll(void);
extern demo_outcome_t Demo_Seek(void);
extern int Demo_StopPlayback(void);

/* The caller can unwind a host frame or terminate only after Rust returns. */
static int Demo_Finish(demo_outcome_t out)
{
	if (out.fatal)
		Sys_Error("%s", out.fatal);
	if (out.cancelled)
		Host_Propagate(1);
	return out.result;
}

int CL_GetMessage(void) { return Demo_Finish(Demo_Poll()); }
void CL_StopPlayback(void) { if (Demo_StopPlayback()) Host_Propagate(1); }
void CL_DemoSeek_f(void) { Demo_Finish(Demo_Seek()); }
