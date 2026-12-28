/* SPDX-License-Identifier: GPL-2.0-or-later
 * The slot and hub originals share real FILEs with the original inventory,
 * lightstyle and effect codecs. Do not link the engine archive here. */
#include "quakedef.h"
/* This unused helper was static before server.h exported it. */
#define SV_ParseWorldspawnSky original_worldspawn_sky
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "../../sv_main/tests/sv_main_inv_h2.c"
#pragma GCC diagnostic pop
#undef SV_ParseWorldspawnSky
#include "adapter.h"
void SV_SaveEffects(FILE *file);
void SV_LoadLightstyles(FILE *file, char block[32768]);
void SV_LoadEffects(FILE *file);
int SaveGamestate(qboolean);
static int LoadGamestate(const char *, const char *, int);
static void RestoreClients(int);
int Host_CopyFiles(const char *source, const char *pattern, const char *dest);
#include "original.h"
#include "commands.h"
#include "scenarios.inc"
