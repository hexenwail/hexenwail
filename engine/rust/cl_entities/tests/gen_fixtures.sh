#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# No Rust archive, production client or model adapter participates here.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
source engine/rust/cl_entities/tests/targets.sh
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $#:${1:-} in
    0:|1:--check|2:--check) ;;
    *) echo 'usage: gen_fixtures.sh [--check [benchmark-dir]]' >&2; exit 2 ;;
esac
for renderer in gl gles software; do
    target "$renderer"
    cc "${flags[@]}" "${defs[@]}" "$src/gen_fixtures.c" \
        engine/h2shared/{hashindex,mathlib,sizebuf,texteff}.c common/strlcpy.c \
        -Wl,--gc-sections -lm -o "$work/$renderer"
    "$work/$renderer" > "$work/$renderer.txt"
done
mkdir -p "$src/fixtures"
for renderer in gl gles software; do
    fixture=$src/fixtures/$renderer.txt
    if (($#)); then
        diff -u "$fixture" "$work/$renderer.txt"
        if (($# == 2)); then mv "$work/$renderer" "$2/$renderer-original"; fi
    else
        cp "$work/$renderer.txt" "$fixture"
        wc -lc "$fixture"
    fi
done
