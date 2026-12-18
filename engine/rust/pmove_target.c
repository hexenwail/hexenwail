/* SPDX-License-Identifier: GPL-2.0-or-later
 * HexenWorld player movement globals, from engine/hexenworld/shared/pmove.c.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Keep the C-visible storage in the integrated native client and hwsv.
 * The integrated client uses hw_usercmd_t here, not Hexen II's usercmd_t.
 */
#ifdef H2W_INTEGRATED
#include "../hexen2/quakedef.h"
#include "../hexenworld/shared/pmove.h"
#else
#include "quakedef.h"
#endif

movevars_t	movevars;
playermove_t	pmove;
int		onground;
int		waterlevel;
int		watertype;

vec3_t	player_mins = {-16, -16, 0};
vec3_t	player_maxs = {16, 16, 56};
vec3_t	player_maxs_crouch = {16, 16, 28};
vec3_t	beast_mins = {-48, -48, 0};
vec3_t	beast_maxs = {48, 48, 100};
