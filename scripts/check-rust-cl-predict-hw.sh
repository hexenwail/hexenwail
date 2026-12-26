#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-predict-hw.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_predict_hw/tests
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features cl_predict_hw
lib=$work/target/release/libengine_rs.a

# Compile the original functions beside cl_hw.c against the same target
# structs and callbacks, including the unchanged PlayerMove adapter.
sed -E '/^typedef struct$/,/^} hwcl_/d; /^typedef void /,/ctx\);/d;
    s/(HWCL_Pred[a-zA-Z]+|HWCL_FrameMsec)/C_\1/g;
    s/C_(HWCL_PredStepPmove|HWCL_PredWorldOnly)/\1/g' \
    "$src/original.inc" "$src/original_frame.inc" > "$work/reference.inc"
cc -std=gnu11 -O2 -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -ffunction-sections -fdata-sections -Iengine/hexen2 -Iengine/h2shared \
    -Iengine/rust -Icommon -I"$work" "$src/diff_harness.c" "$lib" "$gc" -lm -o "$work/diff"
"$work/diff"
