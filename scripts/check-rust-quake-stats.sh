#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise the same HUD sender with listen and dedicated server layouts.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features sv_quakestats
link=-Wl,--gc-sections
if [[ $(uname -s) == Darwin ]]; then link=-Wl,-dead_strip; fi
for target in listen h2ded; do
    defs=(-DWEBSOFT -DWEBQUAKE -DNO_SPLASHES)
    if [[ $target == h2ded ]]; then defs=(-DSERVERONLY); fi
    cc -std=gnu11 -Wall -Wextra -Werror -O2 -ffast-math "${defs[@]}" \
        -Iengine/hexen2 -Iengine/h2shared -Icommon engine/tests/quake_stats_test.c \
        "$work/rust/release/libengine_rs.a" "$link" -lm -o "$work/$target"
    "$work/$target"
done
