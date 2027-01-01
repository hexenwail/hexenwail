#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
CC=${CC:-cc}
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
common=("$engine/../common/strlcpy.c" "$engine/../common/strlcat.c" "$engine/../common/qsnprint.c")
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return; fi

# Cargo uses this entry to link the production side, never original.c.
[[ ${VARIANT:-hwsv} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
out=$1
features=sv_ucmd_hw,server_layout
if [[ ${VM_CALLBACKS:-1} == 1 ]]; then
	features+=,vm_callbacks
	flags+=(-DVM_CALLBACKS -I"$engine/rust")
	host=$(bash "$engine/../scripts/build-vm-disposition.sh" "$out" hwsv)
	echo "cargo:rustc-env=VM_HOST_CHECK=$host"
fi
if [[ -z ${RUST_LIB:-} ]]; then
	cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
		--features "$features" --target-dir "$out/engine"
	RUST_LIB=$out/engine/release/libengine_rs.a
fi
"$CC" "${flags[@]}" -O2 -fno-fast-math -ffp-contract=off "$here/cases.c" \
	-DSV_UCMD_HW_LAYOUT "$engine/rust/tests/server_layout.c" "${common[@]}" "$RUST_LIB" "$gc" -lm -o "$out/ucmd"
