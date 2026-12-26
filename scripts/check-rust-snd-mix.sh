#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-snd-mix.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tests=engine/rust/snd_mix/tests
bash "$tests/gen_fixtures.sh" --check
cargo test --offline --release --manifest-path "$tests/../Cargo.toml" | tee "$work/results"
for test in replay_dma speaker_clipping; do
    grep -Fxq "test $test ... ok" "$work/results"
done
# Preserve the independent speaker levels and actual native adapter boundary.
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --features snd_mix --target-dir "$work/rust"
flags=(-std=gnu11 -O3 -fwrapv -fno-strict-aliasing -ffp-contract=off -Wall -Wextra -Werror
       -DWEBSOFT -DWEBQUAKE -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust)
fixture=$tests/driver.c
cc "${flags[@]}" -DORACLE "$fixture" -lm -o "$work/oracle"
cc "${flags[@]}" -c "$fixture" -o "$work/driver.o"
cc "$work/driver.o" "$work/rust/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/live"

"$work/live" 8 > "$work/actual"
cmp "$tests/fixtures/mix.txt" "$work/actual"
"$work/live"
echo 'snd_mix: S16/U8/S8 x 1/2/4/6/8 speakers, 8000..192000 Hz, 2166 checkpoints match' 

# Process CPU time per mixed output frame (48 active looping voices).
"$work/oracle" bench > "$work/c.time"
"$work/live" bench > "$work/rust.time"
paste "$work/c.time" "$work/rust.time" | awk '
    { printf "snd_mix %-10s C %6.2f ns/frame, Rust %6.2f ns/frame (%.2fx)\n", $1, $2, $4, $4/$2 }
    $1 != $3 || $4 > 2 * $2 { fail=1 }
    END { exit fail || NR != 4 }'

bash "$tests/mutants.sh"
