#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
fixture="$here/fixtures/cl_entities_hw.txt"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
cc -std=gnu11 -O2 -Wall -Werror -ffunction-sections -DGLQUAKE -DH2W_INTEGRATED \
    -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
    "$here/gen_fixtures.c" "$engine/h2shared/msg_io.c" "$gc" -o "$work/generate"
"$work/generate" >"$work/fixtures.txt"
case ${1:-} in
    --check) diff -u "$fixture" "$work/fixtures.txt" ;;
    '') mkdir -p "$here/fixtures"; cp "$work/fixtures.txt" "$fixture"; wc -lc "$fixture" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
