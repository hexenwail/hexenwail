#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export OUT=${OUT:-$(mktemp -d)}
if [[ ${PACKETS_ONLY:-0} != 1 ]]; then bash "$here/gen_fixtures.sh" --check; fi
bash "$here/build.sh" replay
SOUND_DRIVER=$OUT/replay/packets cargo test --release --offline --manifest-path "$here/../Cargo.toml" \
    --target-dir "$OUT/cargo" --test replay -- --nocapture
echo 'RESULT: PASS'
