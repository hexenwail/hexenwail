/* sv_main_target.h -- the facts engine/rust/src/sv_main_*.rs read from
 * Hexen II headers.
 *
 * Hexen II only: HexenWorld's server has its own sv_main.c, and no
 * sv_protocol.  CMake compiles this into the targets that link the
 * sv_main_sound feature, hexenwail and h2ded.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_MAIN_TARGET_H
#define SV_MAIN_TARGET_H

#include <stddef.h>

extern const int SvMain_ModelKind;
extern const double SvMain_EngineVersion;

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

/* Live startup check: sizes of server, server_static and client, then offsets of datagram and signon. */
extern const size_t SvMain_ServerLayout[5];

#endif	/* SV_MAIN_TARGET_H */
