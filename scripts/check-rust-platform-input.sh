#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-input.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/platform_input/tests
"$src/gen_fixtures.sh" --check
(( $(wc -l < "$src/fixtures/desktop.txt") >= 476 ))
(( $(wc -l < "$src/fixtures/web.txt") >= 481 ))
cargo test --release --offline --manifest-path engine/rust/platform_input/Cargo.toml \
    --target-dir "$work/replay" | tee "$work/results"
for test in replay_desktop replay_web input_policies; do
    grep -Fxq "test $test ... ok" "$work/results"
done

# Keep the no_std archive ABI probe through both production SDL clients.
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
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" -DSTANDALONE "$src/client.c" "$lib" -lm -o "$work/client"
    "$work/client" > "$work/$renderer.txt"
    diff -u "$src/fixtures/$renderer.txt" "$work/$renderer.txt"
    echo "PASS $renderer SDL input ABI: events, pointer, movement, devices and error paths"
done
