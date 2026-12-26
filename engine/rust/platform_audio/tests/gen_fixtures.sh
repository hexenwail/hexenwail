#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/platform_audio/tests
# The pre-port snd_pan_math.h is the first header in playback's frozen source.
sed '/^#endif.*H2_SND_PAN_MATH_H/q' engine/rust/snd_playback/tests/dma_ref.inc > "$work/pan_ref.h"
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -ffunction-sections -fdata-sections
       -DSDLQUAKE -DNO_SPLASHES -Icommon -Iengine/hexen2 -Iengine/h2shared
       -Ioslibs/windows/SDL3/include -I"$src" -I"$work" "-Wl,--gc-sections,--wrap=calloc,--wrap=free")
"${CC:-cc}" "${flags[@]}" -DGLQUAKE -DGL_DLSYM -Wl,--wrap=dlopen,--wrap=dlclose,--wrap=dlsym,--wrap=dlerror \
    "$src/gen_fixtures.c" -lm -o "$work/desktop"
"${CC:-cc}" "${flags[@]}" -DWEBQUAKE -DWEBSOFT -DNO_ALSA_AUDIO "$src/gen_fixtures.c" -lm -o "$work/web"
"$work/desktop" > "$work/audio.txt"
"$work/web" > "$work/web.txt"
grep '^sdl ' "$work/audio.txt" | diff -u - "$work/web.txt"
fixture=$src/fixtures/audio.txt
case ${1:-} in
    --check) diff -u "$fixture" "$work/audio.txt" ;;
    '') mkdir -p "$src/fixtures"; cp "$work/audio.txt" "$fixture" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
# The gate needs a fresh C timing baseline, never an old machine's clock.
if [[ -n ${AUDIO_TIMING_FILE:-} ]]; then
    "$work/desktop" benchmark > "$AUDIO_TIMING_FILE"
fi
