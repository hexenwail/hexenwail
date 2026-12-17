#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the net_main_h2 release archive}"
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
# Use the real svs.maxclients accessor. Section GC discards unrelated
# datagram callbacks whose engine dependencies are absent in this fixture.
cc -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections \
    "${flags[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
    "$here/diff_harness.c" "$engine/rust/net_dgrm_h2_target.c" \
    "$RUST_LIB" "$gc" -lm -o "$OUT/net_main_diff"
timeout 30 "$OUT/net_main_diff"
