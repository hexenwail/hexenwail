/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * The archived functions expect their host to supply the client globals.
 * No production client adapter or Rust object is used by the generator.
 */
#include "quakedef.h"
#include "cl_csqc.h"
#include "cl_muzzle.h"
#include "cl_hw.h"
#include "texteff.h"
#include "quake_effects.h"

client_static_t cls;
client_state_t cl;
efrag_t cl_efrags[MAX_EFRAGS];
entity_t cl_entities[MAX_EDICTS], cl_static_entities[MAX_STATIC_ENTITIES];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t cl_dlights[MAX_DLIGHTS];
int cl_numvisedicts;
entity_t *cl_visedicts[MAX_VISEDICTS];
cvar_t cl_nolerp, r_lerpmove, r_dlight_profiles;

/* Frozen dependencies from h2shared/texteff.c. The reference client must
 * not get its profile jitter or level reset from the Rust implementation. */
unsigned int TextEff_Rand (unsigned int *state)
{
	unsigned int	x = *state ? *state : 0x9E3779B9u;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

void TextEff_BloodReset (texteff_blood_t *b)
{
	b->start = -1.0;
	b->strength = 0.0f;
	b->remaining = 0.0;
	b->pick = 0;
}

void CL_ClearTEnts (void);
#include "cl_main.c"
#define ORIGINAL
#include "schedule.h"
