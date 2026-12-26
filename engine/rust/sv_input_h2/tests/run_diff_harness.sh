#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the sv_input_h2 release archive}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
case ${VARIANT:-} in
    client) flags=(-DGLQUAKE "$engine/hexen2/view.c") ;;
    h2ded) flags=(-DSERVERONLY) ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
    flags+=(-DVM_CALLBACKS -I"$engine/rust")
    VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" "$VARIANT")
    export VM_HOST_CHECK
fi
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
exe="$OUT/sv_input_$VARIANT"
# common.c supplies the reference q_strncasecmp and both sides' COM_CheckParm.
cc -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections \
    "${flags[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
    "$here/diff_harness.c" "$engine/h2shared/common.c" "$RUST_LIB" "$gc" -lm -o "$exe"
echo "== sv_input_h2: $VARIANT =="
timeout 30 "$exe"
