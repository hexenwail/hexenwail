#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
bash "$(dirname "$0")/../../pr_movement/tests/mutate.sh" pr_builtins "$@" <<'MUTANTS'
random mask|draw & 0x7fff|draw & 0x3fff
round bias|0.5 } else { 0.1|0.4 } else { 0.2
normalize scale|let scale = 1.0 / len;|let scale = 2.0 / len;
yaw return|(current + step, delta)|(current + step, step)
bounds size|hi[i] - lo[i]|hi[i] + lo[i]
radius sign|radius * radius|radius
free entity|if unsafe { field::<i32>(ed, f.free) } != 0 { continue; }|if unsafe { field::<i32>(ed, f.free) } < 0 { continue; }
invalid string|*bad = handle;|*bad = handle + 1;
drop depth|point[2] -= 256.0|point[2] -= 255.0
floor miss|fraction == 1.0|fraction > 1.0
shot height|start[2] += 20.0|start[2] += 19.0
team filter|team > 0.0 && team ==|team > 0.0 && team !=
aim center|if a.center != 0|if a.center == 0
sound attenuation|attenuation * 64.0|attenuation * 63.0
invalid channel|(0..=7).contains|(0..=8).contains
late precache|loading == 0 && ignore == 0|loading == 0 && ignore != 0
precache policy|number == 3 && oem|number == 2 && oem
protocol visibility|printcmds == 0|printcmds != 0
print suppression|level < high|level > high
indexed opcode|MSG_WriteByte(buf, crate::svc_ops::HW_SVC_INDEXED_PRINT)|MSG_WriteByte(buf, 67)
print filter|style < level|style + 1 < level
format substitution|*substituted == 0|*substituted == 1
style clamp|clamp(0, 25)|clamp(0, 24)
self only|spawn & 16 != 0|spawn & 32 != 0
text opcode|TextOpcode::Byte(opcode)|TextOpcode::Byte(crate::svc_ops::SVC_PRINT)
MUTANTS
