#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-tool-path.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rustc --edition=2021 --test -O engine/rust/src/tool_endian.rs -o "$work/endian"
"$work/endian"
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features tools
RUST_LIB="$work/rust/release/libengine_rs.a" bash engine/rust/tool_path/tests/run_diff_harness.sh
