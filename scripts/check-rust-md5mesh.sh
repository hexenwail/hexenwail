#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-md5mesh.sh
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cargo test --release --offline --manifest-path engine/rust/md5mesh/Cargo.toml | tee "$work/results"
for test in math_and_tokenizer_invariants weights_normals_and_rest_pose_invariants fixtures_chain_and_test_end_to_end validation_limits_and_anim_channel_cases ffi_exports_callbacks_and_messages; do
    grep -Fxq "test $test ... ok" "$work/results"
done

: > "$work/quakedef.h"
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features md5mesh --target-dir "$work/target"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$work" -Icommon -Iengine/h2shared \
    engine/rust/md5mesh/tests/diff_harness.c \
    "$work/target/release/libengine_rs.a" \
    -Wl,--wrap=malloc,--wrap=calloc -lm -o "$work/diff_harness"
"$work/diff_harness" engine/tests/md5

bash engine/rust/md5mesh/tests/mutants.sh
