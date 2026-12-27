/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */
/* Shared by the two native scenario drivers. Every command observes the
 * entire movement state, including inactive entities and stale touch slots.
 * Replace process addresses by model IDs, never drop pointer identity. */
#include <inttypes.h>

#define BASIS UINT64_C(14695981039346656037)
static uint64_t digest = BASIS;
static int timing;

static void fold (const void *data, size_t len)
{
	const unsigned char *bytes = data;
	while (len--)
		digest = (digest ^ *bytes++) * UINT64_C(1099511628211);
}
#define FOLD(field) fold (&(field), sizeof (field))

static void record (const char *kind, int index)
{
	if (!timing)
		printf ("%s %d %016" PRIx64 "\n", kind, index, digest);
	digest = BASIS;
}

static void state (const char *kind, int index, const qmodel_t *brush)
{
	playermove_t snapshot;
	memcpy (&snapshot, &pmove, sizeof (snapshot));
	for (int i = 0; i < MAX_PHYSENTS; i++) {
		physent_t *pe = &snapshot.physents[i];
		if (pe->model) {
			CHECK (pe->model == &world || pe->model == brush);
			pe->model = (qmodel_t *)(uintptr_t)(pe->model == &world ? 1 : 2);
		}
	}
	FOLD (snapshot);
	FOLD (onground);
	FOLD (waterlevel);
	FOLD (watertype);
	FOLD (movevars);
	FOLD (player_mins);
	FOLD (player_maxs);
	FOLD (player_maxs_crouch);
	FOLD (beast_mins);
	FOLD (beast_maxs);
	record (kind, index);
}
