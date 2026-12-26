/* SPDX-License-Identifier: GPL-2.0-or-later
 * Minimal Linux ALSA types for the offline device fixture. No ALSA dev package
 * or audio hardware is needed in the Rust harness shell. */
#ifndef AUDIO_TEST_ALSA_H
#define AUDIO_TEST_ALSA_H
#define SND_LIB_MAJOR 1
#define SND_PCM_STREAM_PLAYBACK 0
#define SND_PCM_NONBLOCK 1
#define SND_PCM_ACCESS_MMAP_INTERLEAVED 0
#define SND_PCM_FORMAT_U8 1
#define SND_PCM_FORMAT_S16 2
#define SND_PCM_STATE_PREPARED 2
#define SND_PCM_STATE_RUNNING 3
typedef int snd_pcm_stream_t, snd_pcm_access_t, snd_pcm_format_t, snd_pcm_state_t;
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
typedef struct { void *addr; unsigned first, step; } snd_pcm_channel_area_t;
typedef struct { int state; } snd_pcm_t;
typedef struct { int unused; } snd_pcm_hw_params_t, snd_pcm_sw_params_t;
#endif
