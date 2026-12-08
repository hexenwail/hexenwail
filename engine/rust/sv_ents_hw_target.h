/* sv_ents_hw_target.h -- the per-target facts engine/rust/src/sv_ents_hw.rs
 * reads: HexenWorld's server entity updates, engine/hexenworld/server/
 * sv_ents.c (#469 slice G).
 *
 * hwsv alone compiles this, through engine/rust/sv_ents_hw_target.c, with
 * HexenWorld's headers: entvars_t is hexenworld/shared/progdefs.h's and the
 * svc_* numbers hexenworld/shared/protocol.h's.  The edict, node and world
 * model members the port shares with world.c come from world_target.h.
 *
 * Field order is the contract with sv_ents_hw.rs's SvEntsHwFacts, and
 * engine/rust/tests/abi_layout.c checks it either side of the size_t/int
 * seam.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_ENTS_HW_TARGET_H
#define SV_ENTS_HW_TARGET_H

#include <stddef.h>

typedef struct sv_ents_hw_facts_s
{
	/* qmodel_t: the world model's visible leaf count */
	size_t	model_numleafs;
	/* entvars_t members, relative to v */
	size_t	v_frame, v_scale;
	/* sizeof sv_ents.c's `static byte fatpvs[MAX_MAP_LEAFS/8]' */
	size_t	fatpvs_size;
	/* G2: entvars_t's model, relative to v; edict_t's baseline */
	size_t	v_model, edict_baseline;
	/* G2: client_t members; sizeof (client_frame_t) and its entities */
	size_t	client_protocol, client_playerclass, client_delta_sequence;
	size_t	client_frames, client_frame_size, client_frame_entities;
	/* G2: ddef_t members */
	size_t	ddef_ofs, ddef_s_name;
	/* header constants: CONTENTS_SOLID, svc_nails and svc_packmissile (the
	 * svc_ names are protocol.h macros, so the members cannot be) */
	int	contents_solid, msg_nails, msg_packmissile;
	/* G2: svc_packetentities, svc_deltapacketentities, UPDATE_MASK,
	 * FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH,
	 * PROTOCOL_VERSION_HEXENWAIL_1 */
	int	msg_packetentities, msg_deltapacketentities, update_mask;
	int	fl_class_dependent, max_player_class, max_qpath, protocol_hexenwail_1;
	/* G2: the U_ bits, protocol.h */
	int	u_origin1, u_origin2, u_origin3, u_angle1, u_angle2, u_angle3;
	int	u_frame, u_remove, u_morebits, u_morebits2, u_scale, u_colormap;
	int	u_skin, u_effects, u_model16, u_model, u_sound, u_drawflags;
	int	u_abslight, u_alpha;
} sv_ents_hw_facts_t;

extern const sv_ents_hw_facts_t	SvEntsHw_TargetFacts;

/* The fat PVS buffer SV_FatPVS fills and returns, sized by this target's
 * MAX_MAP_LEAFS. */
unsigned char	*SvEntsHw_FatPvs (void);

/* sv_ents.c's `static int sv_alpha_field_ofs = -1', which the still-C
 * SV_WriteEntitiesToClient reads and SV_ResolveAlphaField sets.  Declared
 * for hwsv in hexenworld/server/server.h. */
extern int	sv_alpha_field_ofs;

#endif	/* SV_ENTS_HW_TARGET_H */
