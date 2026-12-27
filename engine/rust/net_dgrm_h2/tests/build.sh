#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build exactly one implementation. Both use the native codec and driver ABI.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
impl=$1 kind=$2 variant=$3 mode=$4 exe=$5
flags=(-std=gnu11 -O2 -Wall -D_GNU_SOURCE=1 -ffunction-sections -fdata-sections
       -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" -I"$engine/rust")
if [[ -n ${CPPFLAGS:-} ]]; then
    read -ra extra <<< "$CPPFLAGS"
    flags+=("${extra[@]}")
fi
case $variant in
    client) flags+=(-DGLQUAKE) ;;
    h2ded) flags+=(-DSERVERONLY) ;;
    *) echo 'VARIANT must be client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
sources=("$engine/h2shared/sizebuf.c")
case $kind:$mode in
    control:release)
        flags+=(-DCONTROL)
        sources+=("$engine/h2shared/"{common,msg_io}.c "$engine/../common/strlcpy.c") ;;
    data:debug) flags+=(-DDEBUG_BUILD=1) ;;
    data:release) ;;
    *) exit 2 ;;
esac
case $impl in
    original)
        # Keep fixture generation independent of the Rust archive.
        sources+=("$here/gen_fixtures.c" "$engine/../common/q_endian.c")
        if [[ $kind == control ]]; then sources+=("$engine/hexen2/net_dgrm.c"); fi ;;
    rust)
        sources+=("$here/${kind}_cases.c" "$engine/rust/net_udp_socket_target.c" "${RUST_LIB:?}") ;;
    *) exit 2 ;;
esac
cc "${flags[@]}" "${sources[@]}" "$gc" -lm -o "$exe"
