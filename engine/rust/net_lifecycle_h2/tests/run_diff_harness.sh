#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the net_lifecycle_h2 release archive}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
case ${VARIANT:-} in
    client) flags=(-DGLQUAKE "$engine/rust/net_loop_h2_target.c") ;;
    h2ded) flags=(-DSERVERONLY) ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
exe="$OUT/net_lifecycle_$VARIANT"
cc -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections \
    "${flags[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
    "$here/diff_harness.c" "$engine/rust/net_dgrm_h2_target.c" \
    "$engine/h2shared/common.c" "$engine/../common/qsnprint.c" "$RUST_LIB" "$gc" -lm -o "$exe"
for impl in c rust; do
    "$exe" "$impl" > "$exe.$impl.trace"
    # A dedicated server with no usable drivers must terminate via Sys_Error.
    status=0
    "$exe" "$impl" fatal >> "$exe.$impl.trace" || status=$?
    test "$status" = 7
done
diff -u "$exe.c.trace" "$exe.rust.trace"
"$exe" budget
echo "PASS: H2 network lifecycle $VARIANT"
