#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-tool-cmd.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/tool_cmd/tests
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features tool_cmd
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -Iutils/common -Icommon
       "$src/diff_harness.c" common/qsnprint.c)
"${CC:-cc}" "${flags[@]}" "$src/original.c" common/strlcpy.c common/strlcat.c -o "$work/c"
"${CC:-cc}" "${flags[@]}" utils/common/cmdlib.c "$work/rust/release/libengine_rs.a" -o "$work/rs"

fatal() {
    local status=0
    "$work/$1" "$2" >> "$work/$1.trace" || status=$?
    if (( status != 1 )); then
        echo "$1: $2 returned $status, expected COM_Error (1)" >&2
        exit 1
    fi
}
for impl in c rs; do
    "$work/$impl" > "$work/$impl.trace"
    for error in hex copy append alloc; do fatal "$impl" "$error"; done
done
diff -u "$work/c.trace" "$work/rs.trace"
# Larger tokens overran the C buffer; only the Rust parser can run these.
for error in long quoted; do fatal rs "$error"; done
echo 'PASS utility commands: tokens, argv, numbers, case folding, copies, allocation and errors'
