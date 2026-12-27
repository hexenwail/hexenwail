#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$2
ccflags=(-std=gnu11 -fno-strict-aliasing -ffunction-sections -fdata-sections
    -Icommon -Iengine/h2shared -Iengine/hexen2 -Iengine/rust)
libs=()
case $1 in
    original) ;;
    production)
        cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
            --target-dir "$work/rust" --features pr_exec_live,vm_callbacks
        ccflags+=(-DPR_EXEC_LIVE)
        libs+=("$work/rust/release/libengine_rs.a") ;;
    *) exit 2 ;;
esac
for renderer in gl soft; do
    if [[ $renderer == gl ]]; then flags=(-DGLQUAKE); else flags=(-DWEBSOFT -DWEBQUAKE); fi
    "${CC:-cc}" "${ccflags[@]}" "${flags[@]}" -c engine/h2shared/pr_edict.c -o "$work/$renderer.o"
    "${CC:-cc}" "${ccflags[@]}" "${flags[@]}" -O2 -Wall -Werror -Wl,--gc-sections \
        engine/rust/pr_client/tests/cases.c common/crc.c common/qsnprint.c \
        "$work/$renderer.o" "${libs[@]}" -lm -o "$work/$renderer"
done
