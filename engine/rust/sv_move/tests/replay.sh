#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
RUST_LIB=$(realpath "${RUST_LIB:?set RUST_LIB to the release engine archive}")
export OUT RUST_LIB MOVEMENT_DRIVER="$OUT/replay/movement"
case ${1:-} in
    '') bash "$here/gen_fixtures.sh" --check ;;
    --replay-only) ;; # mutation controls
    *) exit 2 ;;
esac
bash "$here/build.sh" replay
cargo test --release --offline --manifest-path "$here/../Cargo.toml" \
    --test replay --target-dir "$OUT/tests" -- --show-output | tee "$OUT/test.log"
grep -Fxq 'test monster_movement ... ok' "$OUT/test.log"
grep -Fxq 'sv_move replay: PASS (180004 cases)' "$OUT/test.log"
echo 'RESULT: PASS'
