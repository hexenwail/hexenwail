/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_g4.c -- the C original of HexenWorld's player and entity frame
 * updates (sv_ents.c, #469 slice G4), as one translation unit, for the
 * differential harness.  run_g4_harness.sh compiles it with -DSV_FIXTURE
 * naming sv_ents_hw_g4.c and SV_WriteEntitiesToClient and
 * SV_WritePlayersToClient renamed with a prefix, so it and the Rust link
 * into one binary: c_ for the C as the source reads in IEEE arithmetic, f_
 * for the same C under the engine's -ffast-math.  Its callees are not
 * renamed: SV_FatPVS, SV_ClearPackedEntities, SV_AddMissileUpdate,
 * SV_EmitPacketEntities, SV_EmitPackedEntities, the MSG_Write* functions and
 * SZ_GetSpace are the already-ported Rust, as in hwsv; EDICT_NUM,
 * PR_GetString, SV_ModelIndex, Mod_LeafPVS, CON_Printf, Sys_Error and
 * SV_Error the harness's, and sv, svs and sv_playermodel its storage.
 *
 * `static' is defined away around the include, as in c_ref_g1.c, so the
 * static SV_WritePlayersToClient takes its prefix and the two copies do not
 * collide.
 */

#include "quakedef.h"

#define static
#include SV_FIXTURE
#undef static
