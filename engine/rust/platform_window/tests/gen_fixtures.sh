#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -Wall -Wextra -Werror -O2 -I"$work" -Iengine/h2shared '-Wl,--gc-sections')
source=tools/platform_window/window.c
for platform in desktop metal browser; do
    defines=()
    case $platform in
        metal) defines=(-DRG_ONLY) ;;
        browser) defines=(-D__EMSCRIPTEN__ -DUSE_GLES) ;;
    esac
    cc "${flags[@]}" "${defines[@]}" -DREFERENCE "$source" -o "$work/reference"
    "$work/reference" > "$work/$platform.trace"
    printf '%s ' "$platform" >> "$work/calls.txt"
    cksum < "$work/$platform.trace" >> "$work/calls.txt"
    # Every setup emits a default, the historical maximum and the sorted
    # mode table. Retain the first instance of each distinct input.
    awk '/^default=/{ label=$0; getline; sub(/ +$/,""); if (!seen[label SUBSEP $0]++) print label, $0 }' \
        "$work/$platform.trace" > "$work/$platform.txt"
    if [[ $platform != desktop ]]; then cmp "$work/desktop.txt" "$work/$platform.txt"; fi
done
dir=engine/rust/platform_window/tests/fixtures
for name in desktop calls; do
    case ${1:-} in
        --check) diff -u "$dir/$name.txt" "$work/$name.txt" ;;
        '') mkdir -p "$dir"; cp "$work/$name.txt" "$dir/" ;;
        *) exit 2 ;;
    esac
done
