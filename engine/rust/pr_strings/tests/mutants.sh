#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
bash "$(dirname "$0")/vm_mutants.sh" pr_strings "$@" <<'MUTANTS'
baseline
image-end|id < self.size|id <= self.size
last-byte|offset <= (strings.size - 2)|offset < (strings.size - 2)
slot-growth|capacity + 256|capacity + 512
pointer-identity|*strings.known.add(i as usize) == text|strcmp(*strings.known.add(i as usize), text) == 0
hole-reuse|return Slot::insert(i, capacity);|return Slot::insert(strings.count, capacity);
zero-allocation|if size == 0|if size < 0
def-bound|i < count {|i <= count {
offset-priority|if (*def).ofs == ofs|if (*def).ofs == ofs + 1
cache-owner|self.owner == defs && strcmp|!defs.is_null() && strcmp
field-stride|ofs as isize * 4|ofs as isize * 2
function-priority|(0..count).rev()|0..count
folded-lookup|if insensitive != 0|if insensitive == 0
bad-handle|self.bad = id;|self.bad = id.wrapping_add(1);
MUTANTS
