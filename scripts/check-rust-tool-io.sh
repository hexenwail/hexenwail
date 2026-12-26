#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-tool-io.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features tool_io
flags=(-std=gnu11 -Wall -Werror -Iutils/common -Icommon)
objects=(utils/common/util_io.c utils/common/cmdlib.c common/qsnprint.c
         "$work/target/release/libengine_rs.a")
for test in util_find_test util_io_test; do
    cc "${flags[@]}" "utils/tests/$test.c" "${objects[@]}" -o "$work/$test"
done
cd "$work"
./util_find_test
./util_io_test

fatal() {
    local status=0
    ./util_io_test "$1" >actual 2>&1 || status=$?
    printf '*** ERROR: ***\n%s\n\n' "$2" | diff -u - actual
    [[ $status == 1 ]]
}
fatal nested 'FindFirst without FindClose'
fatal short 'File read failure'
fatal copy 'Unable to open file absent'
fatal cwd "Couldn't determine current directory"
echo 'PASS: tool_io file bytes, stream cursors, directory search and errors'
