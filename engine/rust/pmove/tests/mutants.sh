#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
bash "$(dirname "$0")/../../pmovetst/tests/mutate.sh" pmove "$@" <<'CONTROLS'
command milliseconds|self.cmd.seconds() as f32|(self.cmd.seconds() * 2.0) as f32
touch order|self.numtouch as usize] = ent;|self.numtouch as usize] = ent + 1;
teleport deadline|self.teleport_time as f64) < self.realtime|self.teleport_time as f64) <= self.realtime
air acceleration|Accel::Air => self.movevars.accelerate|Accel::Air => self.movevars.airaccelerate
jump impulse|self.velocity[2] += 270.0|self.velocity[2] += 269.0
slope precision|onground = if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z|onground = if hit.plane.normal[2] < GROUND_NORMAL_Z as f32
crouch swim|crouched { 600.0 }|crouched { 400.0 }
water ledge timer|self.waterjumptime = 2.0;|self.waterjumptime = 1.0;
spectator friction|friction as f64 * 1.5|friction as f64 * 1.0
freeze buttons|self.cmd.buttons = 0;|self.cmd.buttons = 1;
nudge conversion|x * 8.0) as f32|x * 4.0) as f32
flight axis|advance(wish, u, up)|advance(wish, s, up)
CONTROLS
