/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * gen_fixtures.sh selects world_hull_h2.c or world_hull_hw.c with
 * -DWT_FIXTURE. Only the diagnostic engine-flags copy uses f_* names
 * for the functions and the three box statics.
 *
 * As in engine/rust/world_trace/tests/c_ref.c: the fixtures are world.c's text
 * moved verbatim, `static` included, and world.h now declares SV_InitBoxHull
 * and SV_HullForEntity for their Rust definitions, so `static` is defined away
 * around the include and nowhere else.  It changes linkage, not code.
 */

#include "quakedef.h"

#define static
#include WT_FIXTURE
#undef static
