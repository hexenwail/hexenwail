#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the sv_user_h2 release archive}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -O2 -Wall -Wno-unused-function -ffp-contract=off -fno-fast-math
       -ffunction-sections -fdata-sections)
case ${VARIANT:-} in
    client) flags+=(-DGLQUAKE "$engine/hexen2/view.c") ;;
    h2ded) flags+=(-DSERVERONLY) ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
for friction in default aot; do
    extra=()
    if [[ $friction == aot ]]; then extra+=(-DTEST_AOT); fi
    echo "== sv_user_h2: $VARIANT ($friction friction) =="
    cc "${flags[@]}" "${extra[@]}" "$here/diff_harness.c" "$RUST_LIB" "$gc" -lm -o "$OUT/movement-$friction"
    timeout 30 "$OUT/movement-$friction"
done
