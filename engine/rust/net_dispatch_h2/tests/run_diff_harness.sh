#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# RUST_LIB: release staticlib with net_dispatch_h2 [,h2ded_target].
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the net_dispatch_h2 release archive}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
case ${VARIANT:-} in
    client) flags=(-DGLQUAKE) ;;
    h2ded) flags=(-DSERVERONLY) ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
exe="$OUT/net_dispatch_$VARIANT"
# Section GC keeps discovery, the real client accessor and q_strcasecmp,
# without bringing in unrelated engine startup and driver dependencies.
cc -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections \
    "${flags[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
    "$here/diff_harness.c" "$engine/rust/net_dgrm_h2_target.c" \
    "$engine/h2shared/common.c" "$RUST_LIB" "$gc" -lm -o "$exe"
"$exe" c > "$exe.c.trace"
"$exe" rust > "$exe.rust.trace"
diff -u "$exe.c.trace" "$exe.rust.trace"
"$exe" budget
echo "PASS: H2 network dispatch $VARIANT"
