/* SPDX-License-Identifier: GPL-2.0-or-later
 * SV_SetMoveVars from engine/h2shared/sv_phys.c, before the #294 port.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#include <stdint.h>

#include "sv_phys.c"  /* the actual hwsv cvar storage */
static void C_SetMoveVars (void)
{
	movevars.gravity = sv_gravity.value;
	movevars.stopspeed = sv_stopspeed.value;
	movevars.maxspeed = sv_maxspeed.value;
	movevars.spectatormaxspeed = sv_spectatormaxspeed.value;
	movevars.accelerate = sv_accelerate.value;
	movevars.airaccelerate = sv_airaccelerate.value;
	movevars.wateraccelerate = sv_wateraccelerate.value;
	movevars.friction = sv_friction.value;
	movevars.waterfriction = sv_waterfriction.value;
	movevars.entgravity = 1.0;
}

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
		C_SetMoveVars();
		movevars_t expected = movevars;
		memset(&movevars, 0xa5, sizeof(movevars));
		SV_SetMoveVars();
		if (memcmp(&movevars, &expected, sizeof(expected))) {
			fprintf(stderr, "movevars differ at map spawn %d\n", n);
			return 1;
		}
	}
	puts("hwsv: 4096 cvar snapshots and per-map gravity resets matched C");
	return 0;
}
