#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# nix develop .#rust-harness -c bash scripts/check-rust-cl-predict-hw.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_predict_hw/tests
fixture=$src/fixtures/prediction.txt
bash "$src/gen_fixtures.sh" --check
awk '$1 == "wire" {w += $2} $1 == "select" {s++}
     $1 == "frame" {f++; steps += $4}
     END {exit !(w >= 2049 && s >= 77 && f >= 430 && steps >= 23483)}' "$fixture"
cargo test --release --offline --manifest-path engine/rust/cl_predict_hw/Cargo.toml \
    --target-dir "$work/replay" | tee "$work/tests"
for test in wire_grid selection_grid player_and_brush_bounds frame_history split_and_hold correction_and_clamp; do
    grep -Fxq "test predictor::replay::$test ... ok" "$work/tests"
done

# Exercise the shipping ABI, writer/decoder, frame adapters and PlayerMove
# error recovery against the committed transcript, never a live C oracle.
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features cl_predict_hw,cl_entities_hw
lib=$work/target/release/libengine_rs.a

cc -std=gnu11 -O2 -ffp-contract=off -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -ffunction-sections -fdata-sections -Iengine/hexen2 -Iengine/h2shared \
    -Iengine/rust -Icommon "$src/native.c" "$lib" "$gc" -lm -o "$work/native"
"$work/native" > "$work/native.txt"
diff -u "$fixture" "$work/native.txt"
