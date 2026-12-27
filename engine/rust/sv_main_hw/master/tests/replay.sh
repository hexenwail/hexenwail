#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
part=${1:?expected i1 or i2}
: "${RUST_LIB:?set RUST_LIB to the production release archive}"
[[ ${VARIANT:-} == hw ]] || { echo 'expected VARIANT=hw' >&2; exit 2; }
[[ $part:${VM_CALLBACKS:-0} == i1:0 || $part:${VM_CALLBACKS:-0} == i2:1 ]] || {
	echo 'expected i1 or i2 with VM_CALLBACKS=1' >&2; exit 2;
}
# shellcheck source=engine/rust/sv_main_hw/master/tests/host.sh
source "$(dirname "$0")/host.sh"
OUT=$OUT/audit bash "$here/gen_fixtures.sh" --check "$part"
compile_host replay
run_replay
