#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bash "$here/../../world_link/tests/mutation_runner.sh" "$here" "$@" <<'CASES'
current-boundary	cont <= CONTENTS_CURRENT_0	cont < CONTENTS_CURRENT_0
position-solid	    if trace.startsolid != 0 {	    if trace.allsolid != 0 {
projectile-box	min: [-15.0; 3]	min: [-14.0; 3]
phase-contacts	MOVE_NOMONSTERS | MOVE_PHASE	MOVE_NOMONSTERS | MOVE_MISSILE
monster-flag	touch.flags() & FL_MONSTER != 0	touch.flags() & FL_MONSTER == 0
exit-over-impact	&& best.fraction == 1.0	&& best.fraction <= 1.0
warning-budget	now - last < 5.0	now - last < 4.0
CASES
