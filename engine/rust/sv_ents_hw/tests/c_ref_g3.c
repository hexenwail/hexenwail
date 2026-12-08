/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_g3.c -- the C original of HexenWorld's inventory update (sv_ents.c,
 * #469 slice G3), as one translation unit, for the differential harness.
 * run_g3_harness.sh compiles it with -DSV_FIXTURE naming sv_ents_hw_g3.c and
 * SV_WriteInventory renamed with a prefix, so it and the Rust link into one
 * binary: c_ for the C as the source reads in IEEE arithmetic, f_ for the
 * same C under the engine's -ffast-math.  Its callees are not renamed: the
 * MSG_Write* functions and SZ_GetSpace are the already-ported Rust;
 * PR_GetString, CON_Printf and Sys_Error the harness's, and sv its storage.
 *
 * As in c_ref_g1.c and c_ref_g2.c, `static' is defined away around the
 * include, though this fixture has no file-scope static and no
 * function-local one.
 */

#include "quakedef.h"

#define static
#include SV_FIXTURE
#undef static
