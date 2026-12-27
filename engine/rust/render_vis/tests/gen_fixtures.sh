#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Regenerate only from original.inc. GL and GLES must agree despite the
# different native headers. The gate also requests CPU timings for each.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
here=engine/rust/render_vis/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -O3 -Wall -Wextra -Werror -ffp-contract=off -fno-strict-aliasing
       -ffunction-sections -fdata-sections -Icommon -Iengine/hexen2 -Iengine/h2shared)
for renderer in gl gles websoft; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        websoft) defs=(-DWEBSOFT -DWEBQUAKE) ;;
    esac
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" "$here/gen_fixtures.c" \
        engine/h2shared/mathlib.c -Wl,--gc-sections -lm -o "$work/$renderer"
    args=()
    if [[ -n ${VIS_BENCH_DIR:-} ]]; then args=("$VIS_BENCH_DIR/$renderer.c-times"); fi
    "$work/$renderer" "${args[@]}" >"$work/$renderer.txt"
done
diff -u "$work/gl.txt" "$work/gles.txt"
for fixture in gl.txt websoft.txt; do
    case ${1:-} in
        --check) diff -u "$here/fixtures/$fixture" "$work/$fixture" ;;
        '') mkdir -p "$here/fixtures"; cp "$work/$fixture" "$here/fixtures/" ;;
        *) echo "usage: $0 [--check]" >&2; exit 2 ;;
    esac
    wc -lc "$here/fixtures/$fixture"
done
