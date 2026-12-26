#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-snd-mix.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --features snd_mix --target-dir "$work/rust"
flags=(-std=gnu11 -O3 -fwrapv -fno-strict-aliasing -ffp-contract=off -Wall -Wextra -Werror
       -DWEBSOFT -DWEBQUAKE -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust)
fixture=engine/rust/snd_mix/tests/differential.c
cc "${flags[@]}" -DORACLE "$fixture" -lm -o "$work/oracle"
cc "${flags[@]}" -DPRE_SURROUND "$fixture" -lm -o "$work/pre22"
cc "${flags[@]}" -c "$fixture" -o "$work/driver.o"
cc "$work/driver.o" "$work/rust/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/live"

# Raw DMA bytes (including untouched slots), unclipped wide-gain sums,
# ordered cache requests and channel state after each call. The mono and
# stereo runs form the prefix of the complete trace.
"$work/oracle" 8 > "$work/golden"
"$work/pre22" 2 > "$work/actual"
cmp -n "$(wc -c < "$work/actual")" "$work/golden" "$work/actual"
"$work/live" 8 > "$work/actual"
cmp "$work/golden" "$work/actual"
"$work/live"
echo 'snd_mix: S16/U8/S8 x 1/2/4/6/8 speakers, 8000..192000 Hz, C and Rust buffers identical'

# Process CPU time per mixed output frame (48 active looping voices).
"$work/oracle" bench > "$work/c.time"
"$work/live" bench > "$work/rust.time"
paste "$work/c.time" "$work/rust.time" | awk '
    { printf "snd_mix %-10s C %6.2f ns/frame, Rust %6.2f ns/frame (%.2fx)\n", $1, $2, $4, $4/$2 }
    $1 != $3 || $4 > 2 * $2 { fail=1 }
    END { exit fail || NR != 4 }'

# Exercise the non-SSE2 path even on x86-64. Re-run the #22 mixer mutants
# against the actual Rust source. Each must compile and then fail a level
# check or produce different PCM/state, not just crash.
cp engine/rust/src/{lib,snd_types}.rs "$work/"
variant() {
    sed "$1" engine/rust/src/snd_mix.rs > "$work/snd_mix.rs"
    rustc --edition=2021 --crate-type=staticlib --cfg 'feature="snd_mix"' \
        -C panic=abort -O "$work/lib.rs" -o "$work/variant.a"
    cc "$work/driver.o" "$work/variant.a" -lm -o "$work/variant"
}
variant 's/target_feature = "sse2"/any()/g'
"$work/variant" 8 > "$work/actual"
cmp "$work/golden" "$work/actual"
mutant() {
    local rc=0
    variant "$2"
    "$work/variant" > "$work/report" || rc=$?
    if (( rc == 0 )); then
        "$work/variant" 8 > "$work/actual"
        if ! cmp -s "$work/golden" "$work/actual"; then return; fi
    elif (( rc == 1 )); then
        return
    fi
    echo "snd_mix: mutant $1 survived or failed abnormally ($rc)" >&2
    exit 1
}
mutant drop-last 's/for k in 2\.\.N {/for k in 2..N.saturating_sub(1) {/'
mutant clamp 's/\.clamp(-32768, 32767)//'
mutant stereo 's/ch.extravol\[\.\.extra\].iter().any/ch.extravol.iter().any/'
mutant stale 's/self.extra\[\.\.n\].fill(\[0; SND_EXTRA_CHANNELS\]);/ /'
mutant filter 's/for frame in \&mut self.extra\[\.\.n\]/for frame in \&mut self.extra[..0]/'
mutant volume 's/let g = scale(vol);/let g = vol;/'
mutant cursor 's/for (out, \&sample) in self.extra.iter_mut().zip(src)/for (out, \&sample) in self.extra.iter_mut().zip(\&src[1..])/'
echo 'snd_mix: scalar output identical, seven mixer mutations rejected'
