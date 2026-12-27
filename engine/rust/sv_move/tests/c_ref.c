/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref.c -- the C original of sv_move.c's monster movement, as one
 * translation unit for gen_fixtures.sh. SV_FIXTURE selects either
 * sv_move_h2.c or sv_move_hw.c. SV_Move, SV_PointContents and SV_LinkEdict
 * are the already-ported Rust, and the sv_debugmovestep helpers and
 * PF_changeyaw come from the scenario driver.
 */

#include "quakedef.h"

#define static
#include SV_FIXTURE
#undef static

#ifdef VM_CALLBACKS
/* Use the live builtin with the C step for successful calls only. */
#undef VM_CALLBACKS
#include "pr_server.h"
#include "pr_walkmove.h"
void c_walkmove (void) { PF_walkmove (); }
#endif
