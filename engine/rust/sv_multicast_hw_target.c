/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only storage and layout facts for sv_multicast_hw.rs.
 */
#include "quakedef.h"

_Static_assert (_PRINT_NORMAL == 0 && _PRINT_TERMONLY == 1 && _PRINT_DEVEL == 2, "Rust console print flags");
_Static_assert (MAX_CLIENTS == 32 && sizeof (client_state_t) == sizeof (int), "client mask and state");
_Static_assert (MAX_SOUNDS == 256, "Rust HW sound precache limit");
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
	size_t client_size, state, edict, reliable, datagram;
	size_t leaf_size, leafs, numleafs, origin, mins, maxs, solid;
} SvMulticastHw_TargetFacts = {
	&sv.multicast, svs.clients, &sv.worldmodel, &sv.pvs, &sv.phs,
	sv.sound_precache, &sv.sound_overflow,
	sizeof (client_t), offsetof (client_t, state), offsetof (client_t, edict),
	offsetof (client_t, netchan.message), offsetof (client_t, datagram),
	sizeof (mleaf_t), offsetof (qmodel_t, leafs), offsetof (qmodel_t, numleafs),
	offsetof (edict_t, v.origin), offsetof (edict_t, v.mins), offsetof (edict_t, v.maxs), offsetof (edict_t, v.solid)
};
