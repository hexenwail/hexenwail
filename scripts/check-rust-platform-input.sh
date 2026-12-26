#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-input.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/platform_input/tests
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features platform_input
lib=$work/rust/release/libengine_rs.a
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
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" -DORIGINAL "$src/input.c" -lm -o "$work/original"
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" "$src/input.c" "$lib" -lm -o "$work/ported"
    "$work/original" > "$work/c"
    "$work/ported" > "$work/rs"
    diff -u "$work/c" "$work/rs"
    echo "PASS $renderer SDL input: events, pointer, movement, devices and error paths"
done
