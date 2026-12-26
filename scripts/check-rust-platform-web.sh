#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-web.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
build() {
    cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/rust" --features "$1"
}
lib=$work/rust/release/libengine_rs.a
mkdir "$work/emscripten"
printf '#define EMSCRIPTEN_KEEPALIVE\n' > "$work/emscripten/emscripten.h"
# Distinct tokens record shader selection without a browser, driver or SDK.
printf '#define WEBCANVAS_BLIT_VERT "vertex"\n#define WEBCANVAS_BLIT_FRAG "fragment"\n' > "$work/shaders_gen.h"
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$work" -Wl,--gc-sections)
export TZ=UTC
compare() {
    local want=$1 status impl
    shift
    for impl in original port; do
        status=0
        "$work/$impl" "$@" > "$work/$impl.log" || status=$?
        if [[ $status != "$want" ]]; then
            cat "$work/$impl.log" >&2
            echo "$impl $*: expected status $want, got $status" >&2
            exit 1
        fi
    done
    diff -u "$work/original.log" "$work/port.log"
}
for variant in launcher native browser software; do
    case $variant in
        native)
            build platform_web
            source=tools/platform_web/services.c
            opts=(-DGLQUAKE -DGL_DLSYM) ;;
        browser) source=tools/platform_web/services.c; opts=(-DWEBQUAKE -DWEBSOFT) ;;
        software)
            build platform_web_soft
            source=tools/platform_web/software.c
            opts=(-DWEBQUAKE -DWEBSOFT -Wl,--wrap=realloc) ;;
        launcher)
            build launcher_env
            source=engine/tests/launcherenv_test.c
            opts=() ;;
    esac
    "${CC:-cc}" -Itools/platform_web/reference "${flags[@]}" "${opts[@]}" -DORIGINAL "$source" -lm -o "$work/original"
    "${CC:-cc}" "${flags[@]}" "${opts[@]}" "$source" "$lib" -lm -o "$work/port"
    compare 0
    case $variant in
        native|browser) compare 7 init-error ;;
        software) for failure in {1..8}; do compare 7 "$failure"; done ;;
    esac
    echo "PASS platform_web: $variant"
done
