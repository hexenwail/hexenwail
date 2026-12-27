#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-demo.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_demo
bash "$src/tests/gen_fixtures.sh" --check
awk '$1 == "run" {runs++} $1 == "movie" {movies++; cuts += NF - 4}
     END {exit !(runs >= 14 && movies >= 14 && cuts >= 1804)}' "$src/tests/fixtures/demo.txt"
cargo test --release --offline --manifest-path "$src/Cargo.toml" --target-dir "$work/target" \
    -- --nocapture --test-threads=1 | tee "$work/tests"
# One transcript each for GLQUAKE/H2W_INTEGRATED and WEBSOFT/WEBQUAKE.
[[ $(grep -Fxc 'test replay::demo_transcript ... ok' "$work/tests") == 2 ]]
for test in transport_clock wire_bits_and_short_angles sparse_rewind_index; do
    grep -Fxq "test properties::$test ... ok" "$work/tests"
done
