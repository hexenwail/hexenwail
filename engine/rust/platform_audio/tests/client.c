/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "snd_sys.h"
#include "snd_sdl.h"
#include "sdl_inc.h"
_Static_assert(sizeof(SDL_AudioSpec) == 3 * sizeof(int) &&
	       offsetof(SDL_AudioSpec, format) == 0 &&
	       offsetof(SDL_AudioSpec, channels) == sizeof(int) &&
	       offsetof(SDL_AudioSpec, freq) == 2 * sizeof(int), "SDL3 audio spec ABI");
_Static_assert(SNDDRV_ID_SDL == 2 && SND_DEFAULT_SPEED == 44100, "SDL driver constants");
#if HAVE_ALSA_SOUND
#include "snd_alsa.h"
#include <dlfcn.h>
#include <alsa/asoundlib.h>
_Static_assert(SND_PCM_FORMAT_U8 == 1 && SND_PCM_STREAM_PLAYBACK == 0 &&
	       SND_PCM_NONBLOCK == 1 && SND_PCM_ACCESS_MMAP_INTERLEAVED == 0 &&
	       SND_PCM_STATE_PREPARED == 2 && SND_PCM_STATE_RUNNING == 3 &&
	       offsetof(snd_pcm_channel_area_t, addr) == 0, "ALSA PCM ABI");
_Static_assert(SNDDRV_ID_ALSA == 1, "ALSA driver ID");
#endif

#define ORIGINAL 0
#include "devices.inc"

#ifndef STANDALONE
int replay_devices(char *buffer, size_t size)
{
	FILE *out = fmemopen(buffer, size, "w");
	if (!out) return -1;
	audio_trace(out);
#if HAVE_ALSA_SOUND
	failed_mapping();
#endif
	int ok = !fflush(out) && !ferror(out);
	long length = ftell(out);
	return fclose(out) || !ok ? -1 : (int)length;
}

/* Bare device controls for Rust's independent properties. */
void request_audio(int rate, int channels, int bits)
{
	desired_speed = rate;
	desired_channels = device_channels = channels;
	desired_bits = bits;
	max_rate = 192000;
#if HAVE_ALSA_SOUND
	odd_buffer = 0;
	map_offset = 37;
#endif
}

const unsigned char *pump_audio(int bytes)
{
	emitted = 0;
	fake.callback(fake.data, &fake, bytes, bytes + 80);
	assert(emitted == bytes);
	return pcm_bytes;
}
#endif
