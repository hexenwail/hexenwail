#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-network.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

port=engine/rust/pr_network
bash "$port/tests/gen_fixtures.sh" --check
[[ $(wc -l < "$port/tests/fixtures/h2.txt") == 246 ]]
[[ $(wc -l < "$port/tests/fixtures/hw.txt") == 205 ]]
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/target" | tee "$work/replay.log"
for test in network_records wire_grid; do
    grep -Fxq "test $test ... ok" "$work/replay.log"
done
