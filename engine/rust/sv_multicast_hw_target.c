/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only storage, layout and wire constants for sv_multicast_hw.rs.
 */
#include "quakedef.h"
#include "sv_sound_target.inc"

extern cvar_t sv_phs;

_Static_assert (MAX_CLIENTS == 32 && sizeof (client_state_t) == sizeof (int), "client mask and state");
_Static_assert (MULTICAST_ALL == 0 && MULTICAST_PHS == 1 && MULTICAST_PVS == 2 &&
                MULTICAST_ALL_R == 3 && MULTICAST_PHS_R == 4 && MULTICAST_PVS_R == 5,
                "update multicast destinations");

const struct {
	sizebuf_t *multicast;
	client_t *clients;
	qmodel_t **world;
	byte **pvs, **phs;
	const char **sounds;
	qboolean *overflow;
	int *use_phs;
	size_t client_size, state, edict, reliable, datagram;
	size_t leaf_size, leafs, numleafs, origin, mins, maxs, solid;
	int spawned, bsp, max_sounds, volume, attenuation, default_volume;
	float default_attenuation;
	int stop, update, sound, particle, particle2, particle3, particle4, rain;
	unsigned int normal, developer, terminal;
} SvMulticastHw_TargetFacts = {
	&sv.multicast, svs.clients, &sv.worldmodel, &sv.pvs, &sv.phs,
	sv.sound_precache, &sv.sound_overflow, &sv_phs.integer,
	sizeof (client_t), offsetof (client_t, state), offsetof (client_t, edict),
	offsetof (client_t, netchan.message), offsetof (client_t, datagram),
	sizeof (mleaf_t), offsetof (qmodel_t, leafs), offsetof (qmodel_t, numleafs),
	offsetof (edict_t, v.origin), offsetof (edict_t, v.mins), offsetof (edict_t, v.maxs), offsetof (edict_t, v.solid),
	cs_spawned, SOLID_BSP, MAX_SOUNDS, SND_VOLUME, SND_ATTENUATION, DEFAULT_SOUND_PACKET_VOLUME,
	DEFAULT_SOUND_PACKET_ATTENUATION,
	svc_stopsound, svc_sound_update_pos, svc_sound, svc_particle, svc_particle2, svc_particle3, svc_particle4, svc_raineffect,
	_PRINT_NORMAL, _PRINT_DEVEL, _PRINT_TERMONLY
};
