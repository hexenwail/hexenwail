#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# No Rust library, even for the message readers and packet writers.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
src=engine/rust/cl_parse_h2/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $#:$* in
    '1:--check'|'2:--check inventory') ;;
    0:) mkdir -p "$src/fixtures" ;;
    *) echo "usage: $0 [--check [inventory]]" >&2; exit 2 ;;
esac
for target in WEBSOFT GLQUAKE; do
    "${CC:-cc}" -std=gnu11 -O2 -Wall -Werror -Icommon -Iengine/h2shared -Iengine/hexen2 \
        -Iengine/rust -DTRACE_PARSER -DFROZEN_PARSER -D"$target" "$src"/{gen_fixtures,packets,callbacks,original}.c \
        engine/h2shared/{msg_io,sizebuf}.c common/strlcpy.c -lm -o "$work/gen"
    timeout 8 "$work/gen" "${@:2}" >"$work/$target.txt"
    if [[ ${2:-} == inventory ]]; then
        grep '^inventory ' "$src/fixtures/$target.txt" >"$work/prefix"
        diff -u "$work/prefix" "$work/$target.txt"
    elif [[ ${1:-} == --check ]]; then
        diff -u "$src/fixtures/$target.txt" "$work/$target.txt"
    else
        cp "$work/$target.txt" "$src/fixtures/"
    fi
    wc -lc "$src/fixtures/$target.txt"
done
