#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-parse-h2.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_parse_h2
tests=(inventory inventory_pages sparse_inventory_masks truncated_item step_interval palette)
case $#:${1:-} in
    0:) tests+=(packets sparse_clientdata packed_channels truncated_lightstyle truncated_entity_header js19_deadline temporary_effects) ;;
    1:inventory|1:truncated-item) ;;
    *) echo "usage: $0 [inventory|truncated-item]" >&2; exit 2 ;;
esac

# The Python inventory gate needs only the common prefix, including the
# over-capacity chains. Never feed the Rust-only unterminated item to C.
if (( $# )); then
    bash "$src/tests/gen_fixtures.sh" --check inventory
else
    bash "$src/tests/gen_fixtures.sh" --check
fi
for target in WEBSOFT GLQUAKE; do
    awk 'NF == 13 {rows++; if ($1 == "inventory") inv++}
         END {exit !(inv >= 17 && rows >= 150)}' "$src/tests/fixtures/$target.txt"
done
tests=("${tests[@]/#/replay_suite::}")
cargo test --release --offline --manifest-path "$src/Cargo.toml" --target-dir "$work" \
    -- --exact "${tests[@]}" | tee "$work/tests"
for test in "${tests[@]}"; do
    # Both GLQUAKE and WEBSOFT must run every selected test.
    [[ $(grep -Fxc "test $test ... ok" "$work/tests") == 2 ]]
done
if (( $# == 0 )); then
    bash "$src/tests/mutants.sh" --finale
    echo 'Wrong-gamecode Quake finale mutant rejected'
fi
