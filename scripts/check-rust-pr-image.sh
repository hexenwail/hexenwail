#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-image.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/pr_image
bash "$port/tests/gen_fixtures.sh" --check
records="$port/tests/fixtures/image.txt"
(( $(wc -l < "$records") >= 58 )) || { echo "truncated $records" >&2; exit 1; }

# Exercise the real H2 and HW adapters, separately from the C oracle.
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features pr_exec
bash "$port/tests/compile.sh" "$work" "$work/target/release/libengine_rs.a" > "$work/abi"
diff -u "$records" "$work/abi"

cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" --test replay -- --test-threads=1 | tee "$work/results"
for test in image_and_builtins quake_bindings vector_aliases; do
    grep -Fxq "test $test ... ok" "$work/results" || {
        echo "FAIL: missing pr_image replay $test" >&2
        exit 1
    }
done
