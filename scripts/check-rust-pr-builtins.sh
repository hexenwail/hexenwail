#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-builtins.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/pr_builtins
bash "$port/tests/gen_fixtures.sh" --check
[[ $(wc -l < "$port/tests/fixtures/builtins.txt") -ge 26 ]]
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/target" | tee "$work/log"
for test in builtin_matrix radius_chains; do
    grep -Fxq "test $test ... ok" "$work/log"
done
