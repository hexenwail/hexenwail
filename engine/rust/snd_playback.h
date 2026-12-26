/* SPDX-License-Identifier: GPL-2.0-or-later
 * Client audio ABI. All storage belongs to the calling client. */
#ifndef HW_SND_PLAYBACK_H
#define HW_SND_PLAYBACK_H

typedef struct {
	int channels, view;
	const float *origin, *forward, *right;
} hw_listener_t;

typedef struct {
	unsigned short owner[MAX_CHANNELS];
	int gains[MAX_CHANNELS][SND_MAX_OUTPUT_CHANNELS];
	int end, channels, view;
} hw_static_cache_t;

typedef struct {
	int buffers, previous;
} hw_dma_clock_t;

struct snd_driver_s;
struct snd_driver_s *hw_snd_driver(struct snd_driver_s *, int failed);
typedef struct {
	int rate, bits, channels, requested;
} hw_sound_options_t;
int hw_snd_rate(const char *);
int hw_snd_options(hw_sound_options_t *, const int *, int count, const char *legacy,
		const char *mix, const char *bits, const char *channels, int mono);

channel_t *hw_snd_pick(channel_t *, int painted, int view, int entity, int channel);
void hw_snd_spatialize(channel_t *, const hw_listener_t *);
channel_t *hw_snd_start(channel_t *, const hw_listener_t *, int painted, int entity,
		int channel, const float *origin, float volume, float attenuation);
void hw_snd_loaded(channel_t *, channel_t *, sfx_t *, int length, int painted, int speed);
void hw_snd_stop(channel_t *, int entity, int channel);
void hw_snd_position(channel_t *, int entity, int channel, const float *origin);
int hw_snd_reset(channel_t *, hw_static_cache_t *);
int hw_snd_reserve(hw_static_cache_t *, int *count);
int hw_snd_static(channel_t *, const hw_listener_t *, sfx_t *, int length, int loopstart,
		int painted, const float *origin, float volume, float attenuation);
float hw_snd_ambient(channel_t *, sfx_t *const *, const byte *, int contents,
		float level, double elapsed, float fade);
int hw_snd_listener(hw_static_cache_t *, const hw_listener_t *, const float *origin,
		const float *forward, const float *right);
int hw_snd_update(channel_t *, int count, const hw_listener_t *, hw_static_cache_t *,
		int reuse, int show);
void hw_snd_clear(const volatile dma_t *, int *end);
int hw_snd_schedule(hw_dma_clock_t *, int samples, int channels, int speed, int position,
		float ahead, int *sound, int *painted, int *end);
int hw_snd_block(int *depth, int block);
int hw_snd_raw(portable_samplepair_t *, int *end, int painted, int speed,
		int samples, int rate, int width, int channels, const byte *, float volume);

#endif
