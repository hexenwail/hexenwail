/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Compile the listen host’s renderer bindings against the replay services.
 */
#include "quakedef.h"
#include "cl_entities.h"
#include "texteff.h"
#include "reset.inc"
/* Standalone relink links neither engine storage nor the demo module. */
client_state_t cl;
client_static_t cls;
efrag_t		cl_efrags[MAX_EFRAGS];
entity_t	cl_entities[MAX_EDICTS];
entity_t	cl_static_entities[MAX_STATIC_ENTITIES];
lightstyle_t	cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t	cl_dlights[MAX_DLIGHTS];

int		cl_numvisedicts;

entity_t	*cl_visedicts[MAX_VISEDICTS];
cvar_t cl_nolerp, r_lerpmove, r_dlight_profiles;
const double *const cl_replay_time = &cl.time;
const int *const cl_replay_count = &cl.num_entities;
#include "schedule.h"
