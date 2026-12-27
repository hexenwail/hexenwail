#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
export OUT
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 900)}
unset EFFECT_BASELINE
if [[ ${MUTANT_RUN:-0} != 1 ]]; then
    unset MUTANT_SEEDS
    bash "$here/gen_fixtures.sh" --check
    if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then
        EFFECT_BASELINE=$(awk '$1 == "seconds" {print $2}' "$OUT/opt.log")
        export EFFECT_BASELINE
    fi
fi
bash "$here/build.sh" replay
export EFFECT_DRIVER="$OUT/replay/effects" HARNESS_TIMEOUT=$LIMIT
cargo test --offline --release --manifest-path "$here/../Cargo.toml" \
    --target-dir "$OUT/tests" --test replay -- --show-output | tee "$OUT/test.log"
for test in effects slot_expiry; do
    grep -Fxq "test $test ... ok" "$OUT/test.log"
done
