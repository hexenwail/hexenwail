#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-snd-playback.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cc=${CC:-cc}
tests=engine/rust/snd_playback/tests
fixture=$tests/fixtures/playback.txt
bash "$tests/gen_fixtures.sh" --check
(( $(wc -l < "$fixture") >= 1420 ))
cargo test --offline --release --manifest-path engine/rust/snd_playback/Cargo.toml \
    --target-dir "$work/replay" | tee "$work/results"
for test in replay_client replay_unaligned_pcm dma_timeline device_formats; do
    grep -Fxq "test $test ... ok" "$work/results"
done

# Also exercise the shipped no_std archive across the real client ABI.
flags=(-std=gnu11 -O2 -fwrapv -ffp-contract=off -ffunction-sections -fdata-sections
       -DWEBQUAKE -DWEBSOFT -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust)
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --features playback_client,strlcpy,strlcat --target-dir "$work/rust"
"$cc" "${flags[@]}" -DSTANDALONE "$tests/client.c" engine/h2shared/common.c common/qsnprint.c \
    "$work/rust/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/client"
"$work/client" > "$work/client.out"
cmp "$fixture" "$work/client.out"
echo 'snd_playback: channel state, DMA scheduling, music actions and PCM rings match frozen C'
