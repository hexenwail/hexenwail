#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-rtlights-parse.sh
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cargo test --release --offline --manifest-path engine/rust/rtlights_parse/Cargo.toml | tee "$work/results"
for test in numeric_and_submodel_parsing entity_dialects_intensity_and_targets overflow_truncation_and_switch_limit sidecar_import_and_contribution ffi_exports_roundtrip; do
    grep -Fxq "test $test ... ok" "$work/results"
done

cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features rtlights_parse --target-dir "$work/target"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Iengine/h2shared \
    engine/rust/rtlights_parse/tests/diff_harness.c \
    "$work/target/release/libengine_rs.a" -lm -o "$work/diff_harness"
"$work/diff_harness"
