#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Arguments: build directory, then optionally the engine Rust directory.
set -euo pipefail
work=$1
mkdir -p "$work/emscripten"
printf '#define EMSCRIPTEN_KEEPALIVE\n' > "$work/emscripten/emscripten.h"
# Distinct tokens record shader selection without a browser, driver or SDK.
printf '#define WEBCANVAS_BLIT_VERT "vertex"\n#define WEBCANVAS_BLIT_FRAG "fragment"\n' > "$work/shaders_gen.h"
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$work" '-Wl,--gc-sections')
for variant in launcher native browser software; do
    case $variant in
        native)
            feature=platform_web
            source=tools/platform_web/services.c
            opts=(-DGLQUAKE -DGL_DLSYM) ;;
        browser) feature=platform_web; source=tools/platform_web/services.c; opts=(-DWEBQUAKE -DWEBSOFT) ;;
        software)
            feature=platform_web_soft
            source=tools/platform_web/software.c
            opts=(-DWEBQUAKE -DWEBSOFT '-Wl,--wrap=realloc') ;;
        launcher)
            feature=launcher_env
            source=engine/tests/launcherenv_test.c
            opts=() ;;
    esac
    if [[ $# == 1 ]]; then
        "${CC:-cc}" -Itools/platform_web/reference "${flags[@]}" "${opts[@]}" -DORIGINAL "$source" -lm -o "$work/$variant"
    else
        cargo build --quiet --offline --release --manifest-path "$2/Cargo.toml" \
            --target-dir "$work/rust" --features "$feature"
        "${CC:-cc}" "${flags[@]}" "${opts[@]}" "$source" "$work/rust/release/libengine_rs.a" -lm -o "$work/$variant"
    fi
done
