#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compile the same foreground callbacks with either the archived C (generator)
# or the real target shim and release engine archive (Cargo replay).
set -euo pipefail
cd "$(dirname "$0")/../../../.."
mode=$1 out=$2 suite=$3
engine=${SYS_UNIX_ENGINE:-$PWD/engine/rust}
tests=engine/rust/sys_unix/tests
flags=(-std=gnu11 -O2 -Icommon -Iengine/h2shared)
if [[ $mode == generator ]]; then
    flags+=('-DDRIVER="gen_fixtures.c"')
else
    flags+=('-DDRIVER="../../sys_unix_target.c"')
fi
sources=("$tests/process.c" common/qsnprint.c)
if [[ $mode == replay ]]; then sources+=("$engine/sys_unix_dir.c"); fi
archive() {
    cargo build --quiet --offline --release --no-default-features \
        --manifest-path "$engine/Cargo.toml" --target-dir "$out/rust" --features "$@"
}
if [[ $suite == wasm ]]; then
    triple=wasm32-unknown-emscripten
    if [[ $mode == replay ]]; then
        archive sys_unix --target "$triple"
        sources+=("$out/rust/$triple/release/libengine_rs.a")
    fi
    emcc "${flags[@]}" -DWEBSOFT -DWEBQUAKE -D_NO_SOUND -Iengine/hexen2 "${sources[@]}" \
        -sEXIT_RUNTIME=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=node -o "$out/wasm.js"
    exit 0
fi
mkdir -p "$out/emscripten"
touch "$out/emscripten/emscripten.h"
flags+=(-Wall -Werror -Wno-unused-function -Wno-unused-variable -ffunction-sections -fdata-sections -I"$out")
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
libs=(-lm)
for target in client web h2ded hwsv; do
    case $target in
        client) feature=sys_unix; defs=(-Iengine/hexen2 -DGLQUAKE -DSDLQUAKE -DGL_DLSYM) ;;
        web) feature=sys_unix; defs=(-Iengine/hexen2 -DWEB_FIXTURE -DWEBSOFT -DWEBQUAKE -D_NO_SOUND -DDEMOBUILD) ;;
        h2ded) feature=sys_unix_server; defs=(-Iengine/hexen2 -DSERVERONLY -DH2MP) ;;
        hwsv) feature=sys_unix_hw; defs=(-Iengine/hexenworld/server -Iengine/hexenworld/shared -DH2W -DSERVERONLY) ;;
    esac
    if [[ $mode == replay && $target != web ]]; then
        archive "$feature"
        libs=("$out/rust/release/libengine_rs.a" "$gc" -lm)
    fi
    "${CC:-cc}" "${defs[@]}" "${flags[@]}" "${sources[@]}" "${libs[@]}" -o "$out/$target"
done
