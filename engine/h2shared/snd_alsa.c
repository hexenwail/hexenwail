/* SPDX-License-Identifier: GPL-2.0-or-later
 * ALSA registration and target constants. Device ownership: platform_audio/alsa.rs.
 * Copyright (C) 1999,2004  contributors of the QuakeForge project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#include "snd_sys.h"

#if HAVE_ALSA_SOUND
#include "snd_alsa.h"
#include <dlfcn.h>
#include <alsa/asoundlib.h>

#if SND_LIB_MAJOR < 1 && (SND_LIB_MINOR < 9 || (SND_LIB_MINOR == 9 && SND_LIB_SUBMINOR < 8))
#error Alsa libraries v0.9.8 or newer are required
#endif

const int hw_alsa_dlopen_flags = RTLD_GLOBAL | RTLD_NOW;
const int hw_alsa_s16 = SND_PCM_FORMAT_S16;
const int *const hw_alsa_rates = tryrates;
_Static_assert(SND_PCM_FORMAT_U8 == 1 && SND_PCM_STREAM_PLAYBACK == 0 &&
	       SND_PCM_NONBLOCK == 1 && SND_PCM_ACCESS_MMAP_INTERLEAVED == 0 &&
	       SND_PCM_STATE_PREPARED == 2 && SND_PCM_STATE_RUNNING == 3 &&
	       offsetof(snd_pcm_channel_area_t, addr) == 0, "ALSA PCM ABI");

const char *hw_alsa_device_arg (void)
{
	int i = COM_CheckParm ("-alsadev");
	return i && i < com_argc - 1 ? com_argv[i + 1] : NULL;
}

void hw_alsa_report (const char *device)
{
	Con_Diagf (SND, "Audio backend: ALSA (device: %s, interleaved mmap)\n", device);
}

extern qboolean S_ALSA_Init (dma_t *);
extern void S_ALSA_Shutdown (void);
extern int S_ALSA_GetDMAPos (void);
extern void S_ALSA_LockBuffer (void);
extern void S_ALSA_Submit (void);
extern void S_ALSA_BlockSound (void);
extern void S_ALSA_UnblockSound (void);

snd_driver_t snddrv_alsa =
{
	S_ALSA_Init,
	S_ALSA_Shutdown,
	S_ALSA_GetDMAPos,
	S_ALSA_LockBuffer,
	S_ALSA_Submit,
	S_ALSA_BlockSound,
	S_ALSA_UnblockSound,
	"ALSA",
	SNDDRV_ID_ALSA,
	false,
	NULL
};
#endif
