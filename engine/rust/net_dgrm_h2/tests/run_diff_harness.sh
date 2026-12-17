#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# RUST_LIB: release staticlib with only net_dgrm_h2 (and optionally h2ded_target).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
engine="$(cd "$here/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
RUST_LIB="${RUST_LIB:?set RUST_LIB to the net_dgrm_h2 archive}"
mkdir -p "$OUT"
flags=(-std=gnu11 -O2 -Wall -D_GNU_SOURCE=1 -ffunction-sections -fdata-sections
       -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" -I"$engine/rust")
if [[ -n ${CPPFLAGS:-} ]]; then
    read -ra extra <<< "$CPPFLAGS"
    flags+=("${extra[@]}")
fi
case ${VARIANT:-} in
    client) flags+=(-DGLQUAKE) ;;
    h2ded) flags+=(-DSERVERONLY) ;;
    *) echo 'VARIANT must be client or h2ded' >&2; exit 2 ;;
esac
# Keep just the real datagram ABI and driver dispatch, not discovery or
# connections. Both copies of the data path call the same C sizebuf.
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
for mode in release debug; do
    echo "net_dgrm_h2: $VARIANT $mode"
    if [[ $mode == debug ]]; then flags+=(-DDEBUG_BUILD=1); fi
    exe="$OUT/net_dgrm_$VARIANT-$mode"
    cc "${flags[@]}" "$here/diff_harness.c" "$engine/rust/net_dgrm_h2_target.c" \
        "$engine/h2shared/sizebuf.c" "$engine/../common/q_endian.c" \
        "$RUST_LIB" "$gc" -lm -o "$exe"
    if command -v timeout >/dev/null; then
        timeout 30 "$exe"
    else
        perl -e 'alarm 30; exec @ARGV or die $!' "$exe"
    fi
done
