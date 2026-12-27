#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Sourced by the C audit and the private release replay.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
[[ ${VARIANT:-hwsv} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export OUT
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
ieee=(-fno-fast-math -ffp-contract=off)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 300 || echo 180)}
extra=("$engine/rust/sv_send_hw_target.c")
export fixture="$here/fixtures/send.txt"
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	flags+=(-DVM_CALLBACKS)
	fixture="$here/fixtures/send-vm.txt"
fi

rust_replay() {
	: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_send_hw}"
	if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
		flags+=(-I"$engine/rust")
		VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
		export VM_HOST_CHECK
	fi
	cc "${flags[@]}" "${ieee[@]}" -O2 "$here/gen_fixtures.c" \
		"${extra[@]}" "$RUST_LIB" "$gc" -lm -o "$OUT/send" || return 2
	export REPLAY_LIMIT=$LIMIT REPLAY_CASES=${1:-10000}
	local args=(--release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/replay-target")
	cargo test "${args[@]}" --no-run || return 2
	cargo test "${args[@]}" -- --show-output 2>&1 | tee "$OUT/replay.log" || return 1
	grep -Fxq 'test replay_send ... ok' "$OUT/replay.log"
}
