/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Include the original world_move_h2.c or world_move_hw.c for fixture
 * generation, retaining the externally linkable helpers for other readers.
 * The Rust replay does not link this translation unit.
 */

#include "quakedef.h"

#define static
#include WT_FIXTURE
#undef static
