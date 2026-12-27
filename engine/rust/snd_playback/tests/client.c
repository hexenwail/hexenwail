/* SPDX-License-Identifier: GPL-2.0-or-later
 * Run the real client adapters with the Rust policies, both in Cargo's
 * replay and across the shipped no_std archive boundary. */
#include <math.h>
#include "../../snd_playback_target.c"
#include "snd_sys.h"
#include "snd_codec.h"
#include "snd_codeci.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "midi_drv.h"

extern snd_driver_t *qsnd_driver;
extern dma_t sn;
extern qboolean snd_initialized, sound_started;
extern sfx_t *ambient_sfx[NUM_AMBIENTS];
extern cvar_t ambient_level, ambient_fade, snd_show, _snd_mixahead;
extern snd_stream_t *bgmstream;
extern char bgm_remap_names[256][32];
void S_ProcessCmdline(void);
void BGM_Loop_f(void);

#include "trace.inc"

#ifdef STANDALONE
int main(void)
{
	playback(stdout);
	return fflush(stdout) || ferror(stdout);
}
#else
int playback_trace(char *buffer, size_t size)
{
	FILE *out = fmemopen(buffer, size, "w");
	if (!out) return -1;
	playback(out);
	int ok = !fflush(out) && !ferror(out);
	long length = ftell(out);
	return fclose(out) || !ok ? -1 : (int)length;
}
#endif
