/* SPDX-License-Identifier: GPL-2.0-or-later
 * Renderer-specific client slots for Rust movement and its ABI fixtures.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
_Static_assert(key_game == 0 && K_MWHEELUP == 203 && K_MWHEELDOWN == 204, "button inputs");
float *const cl_wheel_pitch = &cl.wheel_pitch;
_Static_assert(SIGNONS == 4 && MOVETYPE_FLY == 5, "keyboard movement");
const struct {
	vec3_t *angles;
	float *roll;
	const float *movetype, *haste;
	const int *camera, *intermission, *light, *signon;
	usercmd_t *pending;
	const usercmd_t *analog;
	vec3_t *forced;
	double *forced_at;
} CL_Motion = {
	&cl.viewangles, &cl.idealroll, &cl.v.movetype, &cl.v.hasted,
	&cl.v.cameramode, &cl.intermission, &cl.light_level, &cls.signon,
	&cl.pendingcmd, &cl.analogmove, &cl.fixangle_angles, &cl.fixangle_time
};

_Static_assert(clc_frame == 6 && clc_move == 3, "movement packet opcodes");
_Static_assert(ca_connected == 2 && sizeof(cactive_t) == sizeof(int), "connection state");
const struct {
	int *messages;
	const qboolean *playback;
	struct qsocket_s *const *socket;
	const byte *reference, *sequence;
	const double *timestamp;
	const vec3_t *angles;
	usercmd_t *command;
	sizebuf_t *reliable;
	const cactive_t *state;
	const int *signon;
} CL_MoveFields = {
	&cl.movemessages, &cls.demoplayback, &cls.netcon,
	&cl.reference_frame, &cl.current_sequence, cl.mtime, &cl.viewangles, &cl.cmd, &cls.message,
	&cls.state, &cls.signon
};
