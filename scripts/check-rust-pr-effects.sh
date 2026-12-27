#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-effects.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

port=engine/rust/pr_effects
bash "$port/tests/gen_fixtures.sh" --check
for target in listen h2ded; do
    [[ $(wc -l < "$port/tests/fixtures/$target.txt") == 74 ]]
done
[[ $(wc -l < "$port/tests/fixtures/hwsv.txt") == 750 ]]
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/target" | tee "$work/replay.log"
for test in effect_records objective_grid class_wire_grid; do
    grep -Fxq "test $test ... ok" "$work/replay.log"
done
