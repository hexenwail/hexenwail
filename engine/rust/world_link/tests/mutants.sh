#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bash "$here/mutation_runner.sh" "$here" "$@" <<'CASES'
split-tie	if size[0] > size[1]	if size[0] >= size[1]
item-flag	flags(ent) & FL_ITEM != 0	flags(ent) & FL_ITEM == 0
item-bounds	bounds.min[0] -= 15.0;	bounds.min[0] -= 14.0;
leaf-index	/ leaf_size as isize - 1	/ leaf_size as isize - 0
touch-time	*World_GlobalTime() = World_SvTime() as f32;	*World_GlobalTime() = 0.0;
cancel-cursor	SV_LINK_NEXT = core::ptr::null_mut();	if result.is_ok() { SV_LINK_NEXT = core::ptr::null_mut(); }
CASES
