#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-persist.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/pr_persist
bash "$port/tests/gen_fixtures.sh" --check
for entry in h2:41:17 hw:28:10; do
    IFS=: read -r target cases fatal <<<"$entry"
    awk -v cases="$cases" -v fatal="$fatal" \
        '/^case / {n++} /^status 42$/ {errors++}
         END {exit !(n >= cases && errors >= fatal)}' "$port/tests/fixtures/$target.txt"
done
unset RUST_LIB
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" --test replay -- --test-threads=1 | tee "$work/results"
for test in dictionaries_and_host_errors escapes_and_save_limits; do
    grep -Fxq "test $test ... ok" "$work/results" || {
        echo "FAIL: missing pr_persist replay $test" >&2
        exit 1
    }
done
