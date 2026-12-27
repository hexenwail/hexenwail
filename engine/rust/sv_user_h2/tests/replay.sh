#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${VARIANT:?set VARIANT to client or h2ded}"
: "${RUST_LIB:?set RUST_LIB to the sv_user_h2 release archive}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
RUST_LIB=$(realpath "$RUST_LIB")
CARGO_TARGET_DIR=$(realpath "$OUT")/target
export RUST_LIB CARGO_TARGET_DIR
if [[ ${REPLAY_MUTANT:-0} != 1 ]]; then
    export CPU_FILE=$CARGO_TARGET_DIR.c-time
    bash "$here/gen_fixtures.sh" --check "$VARIANT"
fi
args=(--release --offline --manifest-path "$here/../Cargo.toml" --test replay)
cargo test "${args[@]}" --no-run || exit 2
cargo test "${args[@]}" -- --nocapture | tee "$OUT/replay.log" || exit 1
for test in movement noclip; do
    grep -Fx "test $test ... ok" "$OUT/replay.log" >/dev/null
done
