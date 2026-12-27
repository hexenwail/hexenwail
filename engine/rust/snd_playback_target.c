/* SPDX-License-Identifier: GPL-2.0-or-later
 * Playback borrows the active client and BSP leaf, not their renderer layouts.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"

COMPILE_TIME_ASSERT(playback_channels, NUM_AMBIENTS == 4 && MAX_DYNAMIC_CHANNELS == 128 && MAX_CHANNELS == 2048);
COMPILE_TIME_ASSERT(playback_ring, MAX_RAW_SAMPLES == 8192 && SND_MAX_OUTPUT_CHANNELS == 8);
COMPILE_TIME_ASSERT(playback_liquids, CONTENTS_WATER == -3 && CONTENTS_SLIME == -4 && CONTENTS_LAVA == -5);

int hw_snd_viewentity(void) { return cl.viewentity; }

int hw_snd_ambient_leaf(float *origin, int enabled, const byte **levels, int *contents)
{
    if (!cl.worldmodel || cls.state != ca_active)
        return 0;
    mleaf_t *leaf = enabled ? Mod_PointInLeaf(origin, cl.worldmodel) : NULL;
    *levels = leaf ? leaf->ambient_sound_level : NULL;
    *contents = leaf ? leaf->contents : 0;
    return 1;
}

int hw_bgm_disconnected(void) { return cls.state == ca_disconnected; }

int hw_bgm_world_path(unsigned *id)
{
    *id = cl.worldmodel ? cl.worldmodel->path_id : 0;
    return cl.worldmodel != NULL;
}
