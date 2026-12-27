/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * gen_fixtures.sh selects world_trace_h2.c or world_trace_hw.c with
 * -DWT_FIXTURE. Only the diagnostic engine-flags copy uses f_* names.
 *
 * The fixtures are world.c's text moved verbatim, `static` included.  world.h
 * now declares SV_HullPointContents for its Rust definition, and a static
 * definition after a non-static declaration does not compile, so `static` is
 * defined away around the include -- and only there.  That is the one liberty
 * taken with the original, and it changes linkage, not code.
 */

#include "quakedef.h"

#define static
#include WT_FIXTURE
#undef static
