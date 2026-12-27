#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
src=engine/rust/platform_input/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/emscripten"
printf '#define EMSCRIPTEN_KEEPALIVE\n' > "$work/emscripten/emscripten.h"
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$work" '-Wl,--gc-sections')
for renderer in desktop web; do
    case $renderer in
        desktop) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        web) defs=(-DWEBQUAKE -DWEBSOFT) ;;
    esac
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" "$src/gen_fixtures.c" -lm -o "$work/gen"
    "$work/gen" > "$work/$renderer.txt"
    fixture=$src/fixtures/$renderer.txt
    case ${1:-} in
        --check) diff -u "$fixture" "$work/$renderer.txt" ;;
        '') mkdir -p "$src/fixtures"; cp "$work/$renderer.txt" "$fixture"; wc -lc "$fixture" ;;
        *) echo "usage: $0 [--check]" >&2; exit 2 ;;
    esac
done
