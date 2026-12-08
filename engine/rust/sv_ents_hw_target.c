/* sv_ents_hw_target.c -- the facts engine/rust/src/sv_ents_hw.rs needs from
 * hwsv's own headers, and the fat PVS storage.  See sv_ents_hw_target.h.
 * Nothing here is game logic: each value is an offsetof, a sizeof or a header
 * constant.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

/* sv_ents.c's `static byte fatpvs[MAX_MAP_LEAFS/8]' */
static byte	fatpvs[MAX_MAP_LEAFS/8];

const sv_ents_hw_facts_t SvEntsHw_TargetFacts =
{
	offsetof (qmodel_t, numleafs),
	offsetof (entvars_t, frame), offsetof (entvars_t, scale),
	sizeof (fatpvs),
	CONTENTS_SOLID, svc_nails, svc_packmissile
};

unsigned char *SvEntsHw_FatPvs (void)	{ return fatpvs; }
