#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-gl-matrix.sh
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cargo test --release --offline --manifest-path engine/rust/gl_matrix/Cargo.toml | tee "$work/results"
for test in stack_depth_and_errors frustum_depth_mapping_and_ortho transforms_and_mat4_ops ffi_exports_and_aliasing ffi_fatal_sys_error_paths; do
    grep -Fxq "test $test ... ok" "$work/results"
done

: > "$work/quakedef.h"
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features gl_matrix --target-dir "$work/target"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$work" -Iengine/h2shared \
    engine/rust/gl_matrix/tests/diff_harness.c \
    "$work/target/release/libengine_rs.a" -lm -o "$work/diff_harness"
"$work/diff_harness"
