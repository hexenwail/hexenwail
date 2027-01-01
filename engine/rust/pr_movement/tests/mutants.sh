#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
bash "$(dirname "$0")/mutate.sh" pr_movement "$@" <<'MUTANTS'
area box|args.add(6), args.add(9)|args.add(9), args.add(6)
trace mode|*args.add(mode),|*args.add(mode - 1),
step delta|*args, *args.add(3), *args.add(6)|*args, *args.add(4), *args.add(6)
step trace|cvt_c(unsafe { *args.add(9) })|cvt_c(unsafe { *args.add(8) })
refresh threshold|elapsed >= interval|elapsed > interval
free slot|cast::<i32>() == 0|cast::<i32>() >= 0
zero health|cast::<f32>() <= 0.0|cast::<f32>() < 0.0
notarget|& fields.notarget != 0|& fields.notarget == 0
PVS rounding|leaves.wrapping_add(7)|leaves.wrapping_add(0)
solid leaf|Some(leaf as usize)|Some(leaf.wrapping_add(1) as usize)
last recipient|client > clients|client >= clients
local text|slot: -1, text: unsafe { *args }|slot: -1, text: unsafe { *args.add(3) }
command text|slot: client - 1, text: unsafe { *args.add(3) }|slot: client - 1, text: unsafe { *args.add(2) }
zero distance|distance <= 0.0|distance < 0.0
wrong goal|enemy != goal|enemy == goal
partial ground|flags & (rules.partial|flags & (0 * rules.partial
swimming chase|flags & rules.swim == 0|flags & rules.swim != 0
unaligned enemy|enemy % stride != 0|enemy % stride < 0
hidden target|plan.visible = (target != 0)|plan.visible = (target == 0)
fly destination|plan.destination = unsafe { args.add(6) }|plan.destination = unsafe { args.add(5) }
MUTANTS
