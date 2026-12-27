#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bash "$here/../../world_link/tests/mutation_runner.sh" "$here" "$@" <<'CASES'
current-boundary	cont <= CONTENTS_CURRENT_0	cont < CONTENTS_CURRENT_0
position-solid	    if trace.startsolid != 0 {	    if trace.allsolid != 0 {
projectile-box	clip.mins2[i] = -15.0;	clip.mins2[i] = -14.0;
exit-over-impact	&& (*clip).trace.fraction == 1.0	&& (*clip).trace.fraction <= 1.0
warning-budget	now - LAST_WARNING < 5.0	now - LAST_WARNING < 4.0
CASES
