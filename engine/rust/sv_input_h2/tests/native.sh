#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
mode=$1 variant=$2 out=$3
flags=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -O2 -Wall -D_GNU_SOURCE
       -ffunction-sections -fdata-sections)
features=sv_input_h2
case $variant in
    client) flags+=(-DGLQUAKE "$engine/hexen2/view.c") ;;
    h2ded) flags+=(-DSERVERONLY); features+=,h2ded_target ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
flags+=("$engine/h2shared/common.c")
case $mode in
    audit)
        sources=("$here/gen_fixtures.c" "$engine"/h2shared/{msg_io,sizebuf}.c) ;;
    replay)
        if [[ ${VM_CALLBACKS:-1} == 1 ]]; then
            features+=,vm_callbacks
            flags+=(-DVM_CALLBACKS -I"$engine/rust")
            host=$(bash "$engine/../scripts/build-vm-disposition.sh" "$out" "$variant")
            echo "cargo:rustc-env=VM_HOST_CHECK=$host"
        fi
        if [[ -z ${RUST_LIB:-} ]]; then
            cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
                --features "$features" --target-dir "$out/engine"
            RUST_LIB=$out/engine/release/libengine_rs.a
        fi
        sources=("$here/cases.c" "$RUST_LIB") ;;
    *) exit 2 ;;
esac
"${CC:-cc}" "${flags[@]}" "${sources[@]}" "$gc" -lm -o "$out/input"
