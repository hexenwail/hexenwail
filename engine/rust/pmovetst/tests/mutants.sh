#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
bash "$(dirname "$0")/../../pmovetst/tests/mutate.sh" pmovetst "$@" <<'CONTROLS'
bounds selection|if crouched { player_maxs_crouch }|if !crouched { player_maxs_crouch }
brush hull|if crouched { 3 }|if crouched { 1 }
clip offset|from[2] -= z;|from[2] += z;
rotation|trace_angles(pe.angles)|trace_angles([0.0; 3])
entity tie|trace.fraction < total.fraction|trace.fraction <= total.fraction
solid flags|trace.startsolid = 1;|trace.startsolid = 0;
world translation|vector::add(trace.endpos, pe.origin)|vector::sub(trace.endpos, pe.origin)
point contents|model_hull(&pmove.physents[0], 0)|model_hull(&pmove.physents[0], 1)
position validity|trace.startsolid == 0|trace.startsolid != 0
oblique distance|plane_distance(*p, plane.normal, plane.dist)|plane_distance(*p, plane.normal, -plane.dist)
CONTROLS
