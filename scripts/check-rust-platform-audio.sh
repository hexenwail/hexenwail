#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-audio.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/platform_audio/tests
fixture=$src/fixtures/audio.txt
if [[ ${1:-} != --mutant ]]; then
    AUDIO_TIMING_FILE=$work/c.time bash "$src/gen_fixtures.sh" --check
    (( $(grep -c '^sdl ' "$fixture") >= 349 && $(grep -c '^alsa ' "$fixture") >= 62 ))
    grep '^sdl ' "$fixture" > "$work/web.txt"
fi
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$src" "-Wl,--gc-sections,--wrap=calloc,--wrap=free")
for target in desktop web; do
    sources=(engine/h2shared/snd_sdl.c)
    if [[ $target == desktop ]]; then
        feature=platform_alsa
        defs=(-DGLQUAKE -DGL_DLSYM "-Wl,--wrap=dlopen,--wrap=dlclose,--wrap=dlsym,--wrap=dlerror")
        sources+=(engine/h2shared/snd_alsa.c)
    else
        feature=platform_audio
        fixture=$work/web.txt
        defs=(-DWEBQUAKE -DWEBSOFT -DNO_ALSA_AUDIO)
    fi
    if [[ ${1:-} == --mutant ]]; then
        # tools/test_snd_surround.py compiles one mutated module at a time.
        lib=$2
        ulimit -c 0
    else
        options=()
        tests=(replay_devices_and_failures callback_wraps_in_whole_frames)
        if [[ $target == desktop ]]; then
            tests+=(pcm_buffer_nearest_to_150ms)
        else
            options+=(--no-default-features)
        fi
        cargo test --release --offline --manifest-path "$src/../Cargo.toml" \
            --target-dir "$work/replay" "${options[@]}" | tee "$work/results"
        for test in "${tests[@]}"; do
            grep -Fxq "test $test ... ok" "$work/results"
        done
        cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
            --target-dir "$work/target" --features "$feature"
        lib=$work/target/release/libengine_rs.a
    fi
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" -DSTANDALONE "$src/client.c" "${sources[@]}" "$lib" -lm -o "$work/audio"
    "$work/audio" > "$work/rs"
    # The surround suite distinguishes unified diffs and assertion failures
    # from a broken mutant that did not compile or link.
    diff -u "$fixture" "$work/rs"
    "$work/audio" drivers
    "$work/audio" drivers -safe
    "$work/audio" drivers -s
    "$work/audio" drivers -nosound
    "$work/audio" drivers -sndalsa
    "$work/audio" drivers -sndsdl -sndalsa
    if [[ $target == desktop ]]; then "$work/audio" failed-mapping > /dev/null; fi
    echo "PASS $target audio: backend calls, diagnostics, DMA state and PCM bytes"
    if [[ ${1:-} == --mutant ]]; then break; fi
    if [[ $target == desktop ]]; then
        "$work/audio" benchmark > "$work/rs.time"
        awk 'NR == 1 { c = $1 }
             END { printf "SDL stream: C %.2f ns/callback, Rust %.2f ns/callback\n", c, $1
                   exit !(NR == 2 && c > 0 && $1 > 0 && $1 <= c * 2) }' "$work/c.time" "$work/rs.time" >&2
    fi
done
