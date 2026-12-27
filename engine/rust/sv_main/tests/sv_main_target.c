/* One replay archive runs against all three sets of model headers.
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_main_target.h"

#if defined(SERVERONLY)
const int SvMain_ModelKind = 0;
#elif defined(GLQUAKE)
const int SvMain_ModelKind = 2;
#else
const int SvMain_ModelKind = 1;
#endif

#ifndef SERVERONLY
/* gl_screen.c's / screen.c's; no header declares it (sv_main.c had its own) */
extern	float		scr_centertime_off;
static const sv_loading_t sv_loading = {
	&scr_centertime_off, &total_loading_size, &current_loading_size,
	&loading_stage, D_ShowLoadingSize, SCR_EndLoadingPlaque
};
#endif

const sv_main_spawn_facts_t SvMainSpawn_TargetFacts =
{
#ifndef SERVERONLY
	&sv_loading,
#else
	NULL,
#endif
#if defined(GLQUAKE)
	(int *)&flush_textures,
#else
	NULL,
#endif
};
