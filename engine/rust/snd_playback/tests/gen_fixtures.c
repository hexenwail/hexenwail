/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#define PLAYBACK_ORACLE 1
#include "dma_ref.inc"
#include "startup_ref.inc"
#include "music_ref.inc"

cvar_t bgmvolume, midi_volume, bgmtype;
#include "trace.inc"

int main(void)
{
	playback(stdout);
	return fflush(stdout) || ferror(stdout);
}
