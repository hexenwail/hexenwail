/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifdef STANDALONE
#include "quakedef.h"
#include "snd_sys.h"
#include "snd_sdl.h"
#include "sdl_inc.h"
#if HAVE_ALSA_SOUND
#include "snd_alsa.h"
#include <dlfcn.h>
#include <alsa/asoundlib.h>
#endif
#else
#include "../../../h2shared/snd_sdl.c"
#if HAVE_ALSA_SOUND
#include "../../../h2shared/snd_alsa.c"
#endif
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
