#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_content/tests
for renderer in gl gles software; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        software) defs=(-DWEBQUAKE -DWEBSOFT) ;;
    esac
    # Compile the actual renderer callbacks without pulling in unrelated
    # model, texture upload and GL entry points.
    if [[ $renderer == software ]]; then
        sed -n '/^static void Mod_SetDrawingFlags(/,/^}/p' engine/h2shared/model.c
    else
        sed -n '/^static bspx_lmlumps_t[[:space:]]*mod_lmlumps;/,/^}/p; /^static void Mod_SetDrawingFlags(/,/^}/p' engine/h2shared/gl_model.c
    fi > "$work/brush_renderer.inc"
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections \
        -Icommon -Iengine/h2shared -Iengine/hexen2 -I"$work" "${defs[@]}" \
        "$src/brush.c" engine/h2shared/{common,bspx}.c common/{qsnprint,strlcat}.c \
        "$1" -Wl,--gc-sections -lm -o "$work/$renderer"
    printf '%s: ' "$renderer"
    "$work/$renderer"
done
