/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Include the original world_link_h2.c or world_link_hw.c for fixture
 * generation. Export the statics so the driver can check sv_link_next
 * after each walk. The Rust replay does not link this translation unit.
 */

#include "quakedef.h"

#define static
#include WT_FIXTURE
#undef static
