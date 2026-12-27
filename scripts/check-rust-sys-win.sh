#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Audit the C-only records, then replay each target against them in isolation.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
crate="$root/engine/rust/sys_win"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

bash "$crate/tests/gen_fixtures.sh" --check
for target in client h2ded hwsv; do
    case "$target" in
        client) feature=sys_win; count=31 ;;
        h2ded) feature=h2ded_target; count=25 ;;
        hwsv) feature=hwsv_target; count=24 ;;
    esac
    # One extra input record covers the opposite plain-char signedness.
    [[ $(wc -l <"$crate/tests/fixtures/$target.txt") -eq $((count + 1)) ]]
    cargo test --release --offline --manifest-path "$crate/Cargo.toml" \
        --target-dir "$work/target" --features "$feature" --test replay \
        -- --test-threads=1 | tee "$work/log"
    for test in process_traces argv_packing; do
        grep -Fxq "test $test ... ok" "$work/log" || {
            echo "FAIL sys_win $target: missing $test" >&2
            exit 1
        }
    done
    echo "PASS sys_win $target: $count process traces match"
done
