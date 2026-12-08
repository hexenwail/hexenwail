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
	/* header constants: CONTENTS_SOLID, svc_nails and svc_packmissile (the
	 * svc_ names are protocol.h macros, so the members cannot be) */
	int	contents_solid, msg_nails, msg_packmissile;
} sv_ents_hw_facts_t;

extern const sv_ents_hw_facts_t	SvEntsHw_TargetFacts;

/* The fat PVS buffer SV_FatPVS fills and returns, sized by this target's
 * MAX_MAP_LEAFS. */
unsigned char	*SvEntsHw_FatPvs (void);

#endif	/* SV_ENTS_HW_TARGET_H */
