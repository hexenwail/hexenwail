/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include "pan_ref.h"
#include "sdl.c"
#if HAVE_ALSA_SOUND
#include "alsa.c"
#endif

#define ORIGINAL 1
#define STANDALONE
#include "devices.inc"
