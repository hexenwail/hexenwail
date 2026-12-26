/*
 * sv_user.c -- server code for moving users
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"

edict_t	*sv_player;

/* The client string commands, SV_ExecuteUserCommand, SV_ExecuteClientMessage
 * and SV_UserInit are engine/rust/src/sv_ucmd_hw.rs (#1151); the C originals
 * are frozen in engine/rust/sv_ucmd_hw/tests/original.c. Command replay,
 * including the area walk, is engine/rust/src/sv_user_hw.rs; its C reference
 * is engine/rust/sv_user_hw/tests/sv_user_replay.c. The four cvars are
 * extern for engine/rust/sv_ucmd_hw_target.c. */

cvar_t	cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t	cl_rollangle = {"cl_rollangle", "2.0", CVAR_NONE};
cvar_t	sv_spectalk = {"sv_spectalk", "1", CVAR_NONE};
cvar_t	sv_allowtaunts = {"sv_allowtaunts", "1", CVAR_NONE};

//============================================================================

float *const SvUserHw_RollSpeed = &cl_rollspeed.value;
float *const SvUserHw_RollAngle = &cl_rollangle.value;
