/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Replay chase.c's view outputs through the real command, cvar and hull code.
 */
#include "quakedef.h"
#include <assert.h>

static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
qboolean isDedicated, host_initialized;

void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
}

void Sys_Error(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
	abort();
}

static void command(const char *text, int active)
{
	Cmd_ExecuteString(text, src_command);
	assert(chase_active.integer == active);
}

static void bindings(void)
{
	/* The first release ends a peek even with two keys held. Neither
	 * release owns a mode that was already on when the keys went down. */
	command("+chase 42", 1);
	command("+chase 71", 1);
	command("-chase 71", 0);
	command("-chase 42", 0);
	command("togglechase", 1);
	command("+chase 42", 1);
	command("+chase 71", 1);
	command("-chase 42", 1);
	command("-chase 71", 1);
	command("togglechase", 0);

	/* A late release after a lost key-up cannot undo a subsequent toggle. */
	command("+chase 42", 1);
	command("togglechase", 0);
	command("togglechase", 1);
	command("-chase 42", 1);
	command("chase_active -2", -2);
	command("+chase", -2);
	command("-chase", -2);
	Cvar_Reset("chase_active");
	assert(!chase_active.integer);
}

/* Open between two X planes; both the sight ray and the chase arm can hit.
 * Expected eye and pitch were recorded from chase.c with contraction off. */
static void frame(vec3_t origin, const vec3_t aim, float front, float rear,
		  const vec3_t eye, float pitch)
{
	mplane_t planes[] = {{{1}, front}, {{1}, rear}};
	mclipnode_t nodes[] = {{0, {CONTENTS_SOLID, 1}}, {1, {CONTENTS_EMPTY, CONTENTS_SOLID}}};
	hull_t world = {nodes, planes, 0, 1};
	float result = Chase_Update(&world, aim, origin);
	assert(fabsf(result - pitch) < 0.00001f);
	for (int i = 0; i < 3; i++)
		assert(fabsf(origin[i] - eye[i]) < 0.00001f);
}

#define V(x, y, z) ((vec3_t){x, y, z})
int main(void)
{
	static _Alignas(16) unsigned char arena[MINIMUM_MEMORY];
	Memory_Init(arena, sizeof(arena));
	Chase_Init();
	bindings();
	command("togglechase", 1);

	/* Sight stops at 4096 units. On a miss, pitch aims at world zero. */
	frame(V(10,20,30), V(0,0,0), 4105, -5000, V(-90,20,46), 0);
	frame(V(10,20,30), V(0,0,0), 4107, -5000, V(-90,20,46), 88.0908508f);
	frame(V(10,20,30), V(0,90,0), 5000, -5000, V(10.0000048,-80,46), 88.0908508f);
	frame(V(10,20,30), V(90,0,0), 5000, -5000, V(10.0000048,20,46), 45);
	frame(V(10,20,30), V(-90,0,0), 5000, -5000, V(10.0000048,20,46), 88.0908508f);
	/* Near wall clamps the projected sight distance to one. */
	frame(V(10,20,30), V(-30,0,0), 10.5, -5000, V(-76.6025391,20,46), -15.1434107f);
	frame(V(9,-13,3), V(0,180,0), 81, -12, V(72.96875,-12.9999952,14.5150003), 0);

	Cvar_Set("chase_back", "83.5");
	Cvar_Set("chase_right", "-27.25");
	Cvar_Set("chase_up", "-8.5");
	frame(V(-100,12,50), V(-38.25,35,20), 5000, -5000, V(-134.301193,-43.277874,41.5), 60.7778511f);
	frame(V(-100,12,50), V(-38.25,35,20), 128, -112, V(-106.822395,-3.68464971,51.9868393), -31.7614002f);
	frame(V(-100,12,50), V(28,135,-60), -80, -150, V(-85.0259552,4.16027212,43.0970612), 25.1487198f);

	/* A hit exactly at epsilon counts; one nearer world zero does not. */
	Cvar_Set("chase_up", "0");
	Cvar_Set("chase_right", "0");
	Cvar_Set("chase_back", "128");
	frame(V(5,0,0), V(0,0,0), 128, 0, V(8.03125,0,0), 0);
	frame(V(5,0,0), V(0,0,0), 128, -0.015625, V(-123,0,0), 0);
	Cvar_Reset("chase_back");
	Cvar_Reset("chase_up");
	frame(V(10,20,30), V(0,0,0), 5000, -5000, V(-90,20,46), 88.0908508f);
	return 0;
}
