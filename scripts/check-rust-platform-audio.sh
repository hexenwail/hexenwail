#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-audio.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/platform_audio/tests
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$src" -Wl,--gc-sections,--wrap=calloc,--wrap=free)
for target in desktop web; do
    sources=(engine/h2shared/snd_sdl.c)
    if [[ $target == desktop ]]; then
        feature=platform_alsa
        defs=(-DGLQUAKE -DGL_DLSYM -Wl,--wrap=dlopen,--wrap=dlclose,--wrap=dlsym,--wrap=dlerror)
        sources+=(engine/h2shared/snd_alsa.c)
    else
        feature=platform_audio
        defs=(-DWEBQUAKE -DWEBSOFT -DNO_ALSA_AUDIO)
    fi
    if [[ ${1:-} == --mutant ]]; then
        # tools/test_snd_surround.py compiles one mutated module at a time.
        lib=$2
        ulimit -c 0
    else
        cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
            --target-dir "$work/target" --features "$feature"
        lib=$work/target/release/libengine_rs.a
    fi
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" "$src/differential.c" "${sources[@]}" "$lib" -lm -o "$work/audio"
    "$work/audio" reference > "$work/c"
    "$work/audio" live > "$work/rs"
    diff -u "$work/c" "$work/rs"
    if [[ $target == desktop ]]; then "$work/audio" failed-mapping > /dev/null; fi
    echo "PASS $target audio: backend calls, diagnostics, DMA state and PCM bytes"
    if [[ ${1:-} == --mutant ]]; then break; fi
    if [[ $target == desktop ]]; then "$work/audio" benchmark > /dev/null; fi
done
