#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
bash "$(dirname "$0")/../../pr_strings/tests/vm_mutants.sh" pr_persist "$@" <<'MUTANTS'
baseline
image-key|PLAYER => c"qc.player"|PLAYER => c"qc.program"
save-filter|def.kind & SAVE == 0|def.kind & SAVE != 0
vector-tail|v[2] == 0|v[1] == 0
negative-zero|v[0] == 0|v[0] & i32::MAX == 0
function-prefix|*words } >= quake_first|*words } > quake_first
float-format|c"%f".as_ptr(), number(0)|c"%.2f".as_ptr(), number(0)
crc-check|value != checksum|value == checksum
world-music|self.world != 0 && self.quake_map != 0|self.world != 0
translation|*sounds = atoi(token)|*sounds = 0
sky-warning|b"skyname"|b"skyname_"
light-alias|b"light" => c"light_lev"|b"light" => c"light"
global-limit|self.key[..64]|self.key[..63]
escape|ch = b'\n'|ch = b'n'
angle-limit|let mut angle = [0; 32]|let mut angle = [0; 64]
vector-short|return Store::ShortVector|return Store::Done
entity-index|*number = atoi(value)|*number = atoi(value) + 1
quake-function|dict.mode > 0|dict.mode > 1
MUTANTS
