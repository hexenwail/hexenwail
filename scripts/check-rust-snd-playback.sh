#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-snd-playback.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cc=${CC:-cc}
fixture=engine/rust/snd_playback/tests/differential.c
flags=(-std=gnu11 -O2 -fwrapv -ffp-contract=off -ffunction-sections -fdata-sections
       -DWEBQUAKE -DWEBSOFT -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust)
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --features snd_playback,strlcpy,strlcat --target-dir "$work/rust"
"$cc" "${flags[@]}" -c engine/h2shared/common.c -o "$work/common.o"
"$cc" "${flags[@]}" -c common/qsnprint.c -o "$work/print.o"
for version in oracle live; do
    defs=()
    if [[ $version == oracle ]]; then defs=(-DORACLE); fi
    "$cc" "${flags[@]}" "${defs[@]}" "$fixture" "$work/common.o" "$work/print.o" \
        "$work/rust/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/$version"
    "$work/$version" > "$work/$version.out"
done
cmp "$work/oracle.out" "$work/live.out"
echo 'snd_playback: channel state, DMA scheduling, music actions and PCM rings match frozen C'
