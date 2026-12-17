#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# RUST_LIB: release staticlib with net_dgrm_control [,h2ded_target].
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
engine="$(cd "$here/../../.." && pwd)"
OUT="${OUT:-$(mktemp -d)}"
RUST_LIB="${RUST_LIB:?set RUST_LIB to the net_dgrm_control archive}"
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
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
exe="$OUT/net_dgrm_control_$VARIANT"
cc "${flags[@]}" "$here/control_harness.c" "$here/control_original.c" \
    "$engine/rust/net_dgrm_h2_target.c" "$engine/h2shared/"{common,msg_io,sizebuf}.c \
    "$engine/../common/"{strlcpy,q_endian}.c "$RUST_LIB" "$gc" -lm -o "$exe"
# Fresh processes isolate file-static command and poll state. Compare the
# entire ordered driver, socket, console, UI and wire trace, not a checksum.
"$exe" c > "$exe.c.trace"
"$exe" rust > "$exe.rust.trace"
diff -u "$exe.c.trace" "$exe.rust.trace"
"$exe" budget
echo "PASS: H2 datagram control $VARIANT"
