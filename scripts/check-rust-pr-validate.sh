#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-validate.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

port=engine/rust/pr_validate
bash "$port/tests/gen_fixtures.sh" --check
records="$port/tests/fixtures/validate.txt"
(( $(wc -l < "$records") >= 216 )) || { echo "truncated $records" >&2; exit 1; }

# Keep the production PR_* wrappers in the gate, not in the C oracle.
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features pr_exec_live
bash "$port/tests/compile.sh" "$work" "$work/target/release/libengine_rs.a" > "$work/abi"
diff -u "$records" "$work/abi"

cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" --test replay -- --test-threads=1 | tee "$work/results"
for test in validation only_branch_operand_is_signed return_span first_failure_after_tail_request; do
    grep -Fxq "test $test ... ok" "$work/results" || {
        echo "FAIL: missing pr_validate replay $test" >&2
        exit 1
    }
done
