/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h1.c -- the C original of HexenWorld's scoreboard and userinfo
 * functions (sv_main.c, #469 slice H1), as one translation unit, for the
 * differential harness.  run_h1_harness.sh compiles it with -DSV_FIXTURE
 * naming sv_main_hw_h1.c and SV_CalcPing, SV_FullClientUpdate and
 * SV_ExtractFromUserinfo renamed with a prefix, so it and the Rust link into
 * one binary: c_ for the C as the source reads in IEEE arithmetic, f_ for
 * the same C under the engine's -ffast-math.  Its callees are not renamed:
 * Info_ValueForKey, Info_SetValueForKey, Info_RemovePrefixedKeys, q_strlcpy,
 * the MSG_Write* functions and SZ_GetSpace are the already-ported Rust, as
 * in hwsv; q_strcasecmp and q_snprintf the engine's C, compiled into the
 * harness; CON_Printf and Sys_Error the harness's, and svs, sv, realtime,
 * the cvars and sv_globals its storage.
 */

#include "quakedef.h"

#include SV_FIXTURE
