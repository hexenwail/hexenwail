#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Use the same C caller, globals and timer inputs with one provider per binary.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
mode=$1 variant=$2 out=$3
mkdir -p "$out"
cc=("${CC:-cc}" -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections
    -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common")
if [[ -n ${CPPFLAGS:-} ]]; then
    read -r -a extra <<<"$CPPFLAGS"
    cc+=("${extra[@]}")
fi
case $variant in
    client) cc+=(-DGLQUAKE) ;;
    h2ded) cc+=(-DSERVERONLY) ;;
    *) echo 'expected client or h2ded' >&2; exit 2 ;;
esac
observer=$here/observer.c
target=$engine/rust/net_dgrm_h2_target.c
bin=$out/$mode
case $mode in
    generate)
        "${cc[@]}" -DGENERATE "$observer" "$here/net_main_original.c" -lm -o "$bin" ;;
    archive)
        # Keep the production svs.maxclients accessor but discard unreachable drivers.
        case $(uname -s) in
            Darwin) gc=-Wl,-dead_strip ;;
            *) gc=-Wl,--gc-sections ;;
        esac
        "${cc[@]}" "$observer" "$target" "${RUST_LIB:?missing engine archive}" "$gc" -lm -o "$bin" ;;
    cargo)
        for src in "$observer" "$target"; do
            obj=$out/$(basename "$src" .c).o
            "${cc[@]}" -DCARGO_TEST -MMD -c "$src" -o "$obj"
        done
        exit 0 ;;
    *) exit 2 ;;
esac
timeout 30 "$bin"
for local in 0 1; do
    if [[ $variant == h2ded && $local == 1 ]]; then break; fi
    status=0
    timeout 30 "$bin" "$local" 2>&1 || status=$?
    [[ $status == 77 ]] || { echo "expected Sys_Error, got $status" >&2; exit 1; }
done
