#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-mod-placeholder.sh
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cargo test --release --offline --manifest-path engine/rust/mod_placeholder/Cargo.toml | tee "$work/results"
for test in palette_matching_rules_and_ties mdl_header_skin_and_geometry_layout ffi_caching_and_null_palette; do
    grep -Fxq "test $test ... ok" "$work/results"
done

: > "$work/quakedef.h"
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features mod_placeholder --target-dir "$work/target"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$work" -Icommon -Iengine/h2shared \
    engine/rust/mod_placeholder/tests/diff_harness.c \
    "$work/target/release/libengine_rs.a" -o "$work/diff_harness"
"$work/diff_harness"
