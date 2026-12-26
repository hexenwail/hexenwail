/* SPDX-License-Identifier: GPL-2.0-or-later
 * SDL audio registration. Device and callback ownership: platform_audio.rs.
 * Copyright (C) 1999-2005 Id Software, Inc.
 * Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#include "snd_sys.h"

#if HAVE_SDL_SOUND
#include "snd_sdl.h"
#include "sdl_inc.h"

_Static_assert(sizeof(SDL_AudioSpec) == 3 * sizeof(int) &&
	       offsetof(SDL_AudioSpec, format) == 0 &&
	       offsetof(SDL_AudioSpec, channels) == sizeof(int) &&
	       offsetof(SDL_AudioSpec, freq) == 2 * sizeof(int), "SDL3 audio spec ABI");

const int hw_sdl_default_speed = SND_DEFAULT_SPEED;

void hw_sdl_report (const char *driver)
{
	Con_Diagf (SND, "Audio backend: SDL (driver: %s)\n", driver);
}

extern qboolean S_SDL_Init (dma_t *);
extern void S_SDL_Shutdown (void);
extern int S_SDL_GetDMAPos (void);
extern void S_SDL_LockBuffer (void);
extern void S_SDL_Submit (void);
extern void S_SDL_BlockSound (void);
extern void S_SDL_UnblockSound (void);

snd_driver_t snddrv_sdl =
{
	S_SDL_Init,
	S_SDL_Shutdown,
	S_SDL_GetDMAPos,
	S_SDL_LockBuffer,
	S_SDL_Submit,
	S_SDL_BlockSound,
	S_SDL_UnblockSound,
	"SDL",
	SNDDRV_ID_SDL,
	false,
	NULL
};
#endif
