#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-movement.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/pr_movement
bash "$port/tests/gen_fixtures.sh" --check
for target in h2 h2-checked hw; do
    case $target in
        h2) records=129 ;;
        h2-checked) records=154 ;;
        hw) records=88 ;;
    esac
    [[ $(wc -l < "$port/tests/fixtures/$target.txt") -ge $records ]]
done
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/target" | tee "$work/log"
for test in movement_and_callbacks visibility_and_cache_bounds; do
    grep -Fxq "test $test ... ok" "$work/log"
done
