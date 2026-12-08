/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_g2.c -- the C original of HexenWorld's packet entity delta encoding
 * (sv_ents.c, #469 slice G2), as one translation unit, for the differential
 * harness.  run_g2_harness.sh compiles it with -DSV_FIXTURE naming
 * sv_ents_hw_g2.c and every function and file-scope static renamed with a
 * prefix, so it and the Rust link into one binary: c_ for the C as the
 * source reads in IEEE arithmetic, f_ for the same C under the engine's
 * -ffast-math.  Its callees are not renamed: the MSG_Write* functions and
 * SZ_GetSpace are the already-ported Rust; EDICT_NUM, SV_ModelIndex,
 * PR_GetString, ED_NumFieldDefs, ED_FieldDefAt, CON_Printf, Sys_Error and
 * SV_Error the harness's.
 *
 * As in c_ref_g1.c: the fixture is sv_ents.c's text moved verbatim,
 * `static' included, and `static' is defined away around the include and
 * nowhere else, so the renamed statics link like the functions.  Nothing in
 * the fixture has a function-local static.
 */

#include "quakedef.h"

#define static
#include SV_FIXTURE
#undef static
