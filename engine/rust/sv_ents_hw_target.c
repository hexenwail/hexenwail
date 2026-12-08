/* sv_ents_hw_target.c -- the facts engine/rust/src/sv_ents_hw.rs needs from
 * hwsv's own headers, the fat PVS storage and the alpha field offset.  See
 * sv_ents_hw_target.h.  Nothing here is game logic: each value is an
 * offsetof, a sizeof or a header constant.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

/* sv_ents.c's `static byte fatpvs[MAX_MAP_LEAFS/8]' */
static byte	fatpvs[MAX_MAP_LEAFS/8];

/* sv_ents.c's `static int sv_alpha_field_ofs = -1' (slice G2) */
int	sv_alpha_field_ofs = -1;

const sv_ents_hw_facts_t SvEntsHw_TargetFacts =
{
	offsetof (qmodel_t, numleafs),
	offsetof (entvars_t, frame), offsetof (entvars_t, scale),
	sizeof (fatpvs),
	offsetof (entvars_t, model), offsetof (edict_t, baseline),
	offsetof (client_t, protocol), offsetof (client_t, playerclass),
	offsetof (client_t, delta_sequence),
	offsetof (client_t, frames), sizeof (client_frame_t),
	offsetof (client_frame_t, entities),
	offsetof (ddef_t, ofs), offsetof (ddef_t, s_name),
	CONTENTS_SOLID, svc_nails, svc_packmissile,
	svc_packetentities, svc_deltapacketentities, UPDATE_MASK,
	FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH,
	PROTOCOL_VERSION_HEXENWAIL_1,
	U_ORIGIN1, U_ORIGIN2, U_ORIGIN3, U_ANGLE1, U_ANGLE2, U_ANGLE3,
	U_FRAME, U_REMOVE, U_MOREBITS, U_MOREBITS2, U_SCALE, U_COLORMAP,
	U_SKIN, U_EFFECTS, U_MODEL16, U_MODEL, U_SOUND, U_DRAWFLAGS,
	U_ABSLIGHT, U_ALPHA
};

unsigned char *SvEntsHw_FatPvs (void)	{ return fatpvs; }
