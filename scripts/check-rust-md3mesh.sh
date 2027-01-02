#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-md3mesh.sh
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cargo test --release --offline --manifest-path engine/rust/md3mesh/Cargo.toml | tee "$work/results"
for test in range_fits_and_vertex_decoding quad_md3_fixture_layout_and_bounds validation_errors_and_limits edge_cases_clamping_names_shaders_and_bounds ffi_exports_callbacks_and_messages; do
    grep -Fxq "test $test ... ok" "$work/results"
done

: > "$work/quakedef.h"
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features md3mesh --target-dir "$work/target"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$work" -Icommon -Iengine/h2shared \
    engine/rust/md3mesh/tests/diff_harness.c \
    "$work/target/release/libengine_rs.a" -lm -o "$work/diff_harness"
"$work/diff_harness" engine/tests/md3/quad.md3

bash engine/rust/md3mesh/tests/mutants.sh
