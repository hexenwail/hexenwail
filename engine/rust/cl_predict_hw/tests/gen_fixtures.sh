#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
src=engine/rust/cl_predict_hw/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
# Take the native layouts from cl_hw.c and namespace the preserved functions.
# gen_fixtures.c supplies the original slot and movement command conversions.
sed -E '/^typedef struct$/,/^} hwcl_/d; /^typedef void /,/ctx\);/d;
    s/hwcl_predicted_(origin|velocity|valid|onground)/hwcl_result.\1/g;
    s/hwcl_pmove_oldbuttons/hwcl_result.oldbuttons/g;
    s/hwcl_pred_replay_ok/hwcl_result.replayed/g;
    s/hwcl_pred_trace_(ran|part)/hwcl_result.\1/g;
    s/hwcl_pred_trace_solids/hwcl_pred_collider_count/g;
    s/(HWCL_Pred[a-zA-Z]+|HWCL_FrameMsec)/C_\1/g;
    s/C_HWCL_PredWorldOnly/HWCL_PredWorldOnly/g' \
    "$src/original.inc" "$src/original_frame.inc" > "$work/reference.inc"
cc -std=gnu11 -O2 -ffp-contract=off -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -ffunction-sections -fdata-sections -Iengine/hexen2 -Iengine/h2shared \
    -Iengine/rust -Icommon -I"$work" "$src/gen_fixtures.c" "$gc" -lm -o "$work/generate"
"$work/generate" > "$work/prediction.txt"
fixture=$src/fixtures/prediction.txt
case ${1:-} in
    --check) diff -u "$fixture" "$work/prediction.txt" ;;
    '') mkdir -p "$src/fixtures"; cp "$work/prediction.txt" "$fixture" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
