/* snd_mix.c -- DMA and sound-cache boundary for the Rust mixer.
 *
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"

/* Shared with rust/src/snd_mix.rs. The audio driver already holds the
 * DMA lock. Keep scratch storage off the stack, including on the web. */
#define PAINTBUFFER_SIZE 2048
typedef struct
{
	portable_samplepair_t front[PAINTBUFFER_SIZE];
	int extra[PAINTBUFFER_SIZE][SND_EXTRA_CHANNELS];
	int scale[32];
	float intensity, alpha, accum[SND_MAX_OUTPUT_CHANNELS];
} mixer_t;

typedef struct
{
	channel_t *channels;
	const portable_samplepair_t *raw;
	int *time;
	dma_t dma;
	int rawend, total, endtime;
	float volume;
	int next, end, gain;
} paint_job_t;

static mixer_t mixer;
extern void hw_snd_mix_scale (mixer_t *, float);
extern void hw_snd_mix_water (mixer_t *, float, float, double);
extern sfx_t *hw_snd_mix_next (mixer_t *, paint_job_t *, const sfxcache_t *);

void SND_InitScaletable (void)
{
	hw_snd_mix_scale (&mixer, sfxvolume.value);
}

void S_SetUnderwaterIntensity (float target)
{
	hw_snd_mix_water (&mixer, target, snd_waterfx.value, host_frametime);
}

void S_PaintChannels (int endtime)
{
	paint_job_t job = {
		.channels = snd_channels, .raw = s_rawsamples, .time = &paintedtime,
		.dma = {
			.channels = shm->channels, .samples = shm->samples,
			.samplebits = shm->samplebits, .signed8 = shm->signed8,
			.buffer = shm->buffer
		},
		.rawend = s_rawend, .total = total_channels, .endtime = endtime,
		.volume = sfxvolume.value
	};
	sfx_t *sfx;
	const sfxcache_t *cache = NULL;

	/* Loading can move cache blocks or exit through Host_Error. Never hold
	 * a Rust frame or a borrowed sample across the next load. */
	while ((sfx = hw_snd_mix_next (&mixer, &job, cache)) != NULL)
		cache = S_LoadSound (sfx);
}
