#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
bash "$(dirname "$0")/../../pmovetst/tests/mutate.sh" pmove "$@" <<'CONTROLS'
command milliseconds|pmove.cmd.msec as f64 * 0.001|pmove.cmd.msec as f64 * 0.002
touch order|pmove.numtouch as usize] = ent;|pmove.numtouch as usize] = ent + 1;
teleport deadline|pmove.teleport_time as f64) < realtime|pmove.teleport_time as f64) <= realtime
air acceleration|Accel::Air => movevars.accelerate|Accel::Air => movevars.airaccelerate
jump impulse|pmove.velocity[2] += 270.0|pmove.velocity[2] += 269.0
slope precision|onground = if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z|onground = if hit.plane.normal[2] < GROUND_NORMAL_Z as f32
crouch swim|crouched { 600.0 }|crouched { 400.0 }
water ledge timer|pmove.waterjumptime = 2.0;|pmove.waterjumptime = 1.0;
spectator friction|friction as f64 * 1.5|friction as f64 * 1.0
freeze buttons|pmove.cmd.buttons = 0;|pmove.cmd.buttons = 1;
nudge conversion|x * 8.0) as f32|x * 4.0) as f32
flight axis|up[i] * u|up[i] * s
CONTROLS
