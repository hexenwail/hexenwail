#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
mode=$1 variant=$2 out=$3
flags=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -O2 -Wall -Wno-unused-function -ffp-contract=off -fno-fast-math
       -ffunction-sections -fdata-sections)
features=sv_user_h2
case $variant in
    client) flags+=(-DGLQUAKE "$engine/hexen2/view.c") ;;
    h2ded) flags+=(-DSERVERONLY); features+=,h2ded_target ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
case $mode in
    audit)
        # AngleVectors was a shared production dependency. Build it alone,
        # never link the sv_user_h2 archive into the original-only audit.
        cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
            --features mathlib --target-dir "$out/math"
        sources=("$here/gen_fixtures.c" "$out/math/release/libengine_rs.a") ;;
    replay)
        if [[ -z ${RUST_LIB:-} ]]; then
            cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
                --features "$features" --target-dir "$out/engine"
            RUST_LIB=$out/engine/release/libengine_rs.a
        fi
        sources=("$here/cases.c" "$RUST_LIB") ;;
    *) exit 2 ;;
esac
for friction in default aot; do
    extra=()
    if [[ $friction == aot ]]; then extra+=(-DTEST_AOT); fi
    "${CC:-cc}" "${flags[@]}" "${extra[@]}" "${sources[@]}" "$gc" -lm -o "$out/$friction"
done
