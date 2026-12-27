#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
bash "$(dirname "$0")/../../pr_strings/tests/vm_mutants.sh" pr_persist "$@" <<'MUTANTS'
baseline
image-key|PLAYER => c"qc.player"|PLAYER => c"qc.program"
save-filter|def.kind & SAVE == 0|def.kind & SAVE != 0
vector-tail|*v.add(2) == 0|*v.add(1) == 0
negative-zero|if *v == 0|if *v & i32::MAX == 0
function-prefix|*words >= quake_first|*words > quake_first
float-format|c"%f".as_ptr(), number(0)|c"%.2f".as_ptr(), number(0)
crc-check|CStr::from_ptr(value) != CStr|CStr::from_ptr(value) == CStr
world-music|self.world != 0 && self.quake_map != 0|self.world != 0
translation|*self.sounds = atoi(value)|*self.sounds = 0
sky-warning|b"skyname"|b"skyname_"
light-alias|b"light" => c"light_lev"|b"light" => c"light"
global-limit|token, 64);|token, 63);
escape|ch = b'\n'|ch = b'n'
angle-limit|let mut angle = [0; 32]|let mut angle = [0; 64]
vector-short|return Store::ShortVector|return Store::Done
entity-index|*number = atoi(value)|*number = atoi(value) + 1
quake-function|(*dict).mode > 0|(*dict).mode > 1
MUTANTS
