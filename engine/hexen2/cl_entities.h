/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 * Target layout and renderer callbacks for Rust-owned entity pools. */
#include <stddef.h>
#include "cl_hw.h"
#include "cl_muzzle.h"
#include "quake_effects.h"

extern cvar_t r_dlight_profiles;

_Static_assert(sizeof(scoreboard_t) == 16432, "demo scoreboard ABI");
/* Pair with cl_storage.rs: the embedded view model varies by renderer. */
_Static_assert(offsetof(client_state_t, frames) == sizeof(entity_t) +
               (sizeof(void *) == 8 ? 117956 : _Alignof(double) == 8 ? 105608 : 105600) &&
               sizeof(client_frames2_t) == 655364 && sizeof(struct EffectT) == 340 &&
               MAX_CLIENT_STATES == 8192, "client level storage ABI");
_Static_assert(key_game == 0 && K_MWHEELUP == 203 && K_MWHEELDOWN == 204, "button inputs");
_Static_assert(SIGNONS == 4 && MOVETYPE_FLY == 5, "keyboard movement");
_Static_assert(clc_frame == 6 && clc_move == 3, "movement packet opcodes");
_Static_assert(ca_connected == 2 && sizeof(cactive_t) == sizeof(int), "connection state");
_Static_assert(MAX_EDICTS == 32000 && MAX_EFRAGS == 32768 && MAX_VISEDICTS == 16384,
               "cl_storage pool capacities");
#ifdef GLQUAKE
_Static_assert(sizeof(entity_t) == (sizeof(void *) == 8 ? 400 : _Alignof(double) == 8 ? 376 : 364),
               "cl_storage GL entity stride");
#else
_Static_assert(sizeof(entity_t) == (sizeof(void *) == 8 ? 360 : _Alignof(double) == 8 ? 336 : 324),
               "cl_storage software entity stride");
#endif

_Static_assert(sizeof(qboolean) == 4 && sizeof(efrag_t) == 4 * sizeof(void *) &&
	       offsetof(efrag_t, entnext) == 3 * sizeof(void *) && sizeof(dlight_t) == 52 &&
	       sizeof(lightstyle_t) == 72 && sizeof(model_light_t) == 24 &&
	       MAX_DLIGHTS == 128 && MAX_LIGHTSTYLES == 256 && MAX_STYLESTRING == 64 &&
	       GLOW_SETTINGS_COUNT == 10 && ENTALPHA_ZERO == 1 && DRF_TRANSLUCENT == 128,
	       "cl_entities pool ABI");

#ifdef GLQUAKE
#define CL_RENDERER 0
#elif defined(WEBSOFT)
#define CL_RENDERER 1
#else
#define CL_RENDERER 2
#endif

const struct {
	size_t type, flags, profile, extra;
	int renderer;
} CL_RenderLayout = {
	offsetof(qmodel_t, type), offsetof(qmodel_t, flags), offsetof(qmodel_t, light_profile),
	offsetof(qmodel_t, ex_flags), CL_RENDERER
};
_Static_assert(offsetof(pimp_override_t, origin) == 24 &&
               offsetof(pimp_override_t, glow_settings) == (sizeof(void *) == 8 ? 48 : 40),
               "self-light override layout");

void CL_AliasFlash (int index, qboolean event)
{
#ifdef GLQUAKE
	R_AliasMuzzleFlash (index, event);
#else
	(void)index;
	(void)event;
#endif
}

int CL_QuakeLights (int index, int clients)
{
	return QuakeEffects_ClientLights (FS_QuakeMode (), index, clients);
}
#undef CL_RENDERER

_Static_assert(key_message == 2 && clc_disconnect == 2, "disconnect constants");

const struct {
	const vec3_t *eye;
	size_t name, hulls;
} CL_Diagnostics = {
	&r_refdef.vieworg, offsetof(qmodel_t, name), offsetof(qmodel_t, hulls)
};

_Static_assert(mod_sprite == 1 && mod_alias == 2 && MAX_STATIC_ENTITIES == 2048, "fixture ABI");
const size_t cl_fixture_model_type = offsetof(qmodel_t, type);
