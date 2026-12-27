#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Audit the frozen C answers, then replay the Rust foreground processes.
# nix develop .#wasm -c scripts/check-rust-sys-unix.sh --wasm
set -euo pipefail
cd "$(dirname "$0")/../engine/rust/sys_unix"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
suite=native
floor=91
tests=(foreground stdin_and_short_reads)
replay=(cargo test --release --offline --manifest-path Cargo.toml --target-dir "$work/target")
if [[ ${1:-} == --wasm ]]; then
    suite=wasm
    floor=3
    tests=(foreground)
    replay+=(--features wasm)
fi
bash tests/gen_fixtures.sh "$@" --check
count=$(grep -c '^@@' "tests/fixtures/$suite.txt")
((count >= floor)) || { echo "FAIL sys_unix $suite: $count records" >&2; exit 1; }
"${replay[@]}" --test replay -- --test-threads=1 | tee "$work/test.log"
for test in "${tests[@]}"; do
    grep -Fxq "test $test ... ok" "$work/test.log" || { echo "FAIL missing $test" >&2; exit 1; }
done
echo "PASS sys_unix $suite: $count frozen foreground processes"
