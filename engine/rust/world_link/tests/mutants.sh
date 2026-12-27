#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bash "$here/mutation_runner.sh" "$here" "$@" <<'CASES'
split-tie	if size[0] > size[1]	if size[0] >= size[1]
item-bounds	*absmin.add(0) -= 15.0;	*absmin.add(0) -= 14.0;
leaf-index	/ f.leaf_size as isize - 1	/ f.leaf_size as isize - 0
touch-time	*World_GlobalTime() = World_SvTime() as f32;	*World_GlobalTime() = 0.0;
cancel-cursor	return result;	SV_LINK_NEXT = lnext; return result;
CASES
