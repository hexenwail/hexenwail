#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-strings.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/pr_strings
bash "$port/tests/gen_fixtures.sh" --check
awk '/^field / {fields++} /^function / {functions++} /^status .* 77$/ {fatal++}
     END {exit !(fields >= 7 && functions >= 8 && fatal >= 6)}' "$port/tests/fixtures/dictionary.txt"
unset RUST_LIB
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" --test replay -- --test-threads=1 | tee "$work/results"
for test in dictionary_and_host_errors colliding_names; do
    grep -Fxq "test $test ... ok" "$work/results" || {
        echo "FAIL: missing pr_strings replay $test" >&2
        exit 1
    }
done
