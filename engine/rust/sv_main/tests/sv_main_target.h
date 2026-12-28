/* Replay-only model and loading layouts.
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_MAIN_TARGET_H
#define SV_MAIN_TARGET_H

#include <stddef.h>

extern const int SvMain_ModelKind;

/* NULL on success; consume the diagnostic before the next va() call. */
const char *SvMain_TryCreateBaseline (void);

/* sv_main_spawn.rs (E2 / slice E of #469): SV_SpawnServer and the map_checks
 * readout. Loading state is absent on dedicated builds; only GL builds
 * provide the texture flush flag. */

typedef struct sv_loading_s
{
	float *center_time_off;
	int *total, *current, *stage;
	void (*show)(void);
	void (*end)(void);
} sv_loading_t;

typedef struct sv_main_spawn_facts_s
{
	const sv_loading_t *loading;
	int *flush_textures;
} sv_main_spawn_facts_t;

extern const sv_main_spawn_facts_t	SvMainSpawn_TargetFacts;

#endif	/* SV_MAIN_TARGET_H */
