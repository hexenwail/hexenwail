/* SPDX-License-Identifier: GPL-2.0-or-later
 * SV_SetMoveVars from engine/h2shared/sv_phys.c, before the #294 port.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#include <stdint.h>

/* The archive owns the hwsv cvars. server.h already declares sv_maxspeed. */
extern cvar_t sv_gravity, sv_stopspeed, sv_spectatormaxspeed;
extern cvar_t sv_accelerate, sv_airaccelerate, sv_wateraccelerate;
extern cvar_t sv_friction, sv_waterfriction;

int main (void)
{
	cvar_t *vars[] = { &sv_gravity, &sv_stopspeed, &sv_maxspeed, &sv_spectatormaxspeed,
		&sv_accelerate, &sv_airaccelerate, &sv_wateraccelerate, &sv_friction, &sv_waterfriction };
	uint32_t seed = 0x4d564152;
	for (int n = 0; n < 4096; ++n) {
		for (size_t i = 0; i < sizeof(vars) / sizeof(*vars); ++i) {
			seed = seed * 1664525u + 1013904223u;
			uint32_t bits = n == 0 ? 0x80000000u : seed;
			memcpy(&vars[i]->value, &bits, sizeof(bits));
		}
		memset(&movevars, 0xa5, sizeof(movevars));
		SV_SetMoveVars();
		if (fwrite (&movevars, sizeof(movevars), 1, stdout) != 1) return 1;
	}
	return 0;
}
