#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
# shellcheck source=engine/rust/world_trace/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"
OUT=$OUT VARIANT=$VARIANT bash "$here/gen_fixtures.sh" --check
run_replay
