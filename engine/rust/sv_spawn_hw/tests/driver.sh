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
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 400)}
extra=("$engine/../common/strlcpy.c" "$engine/../common/qsnprint.c")
export fixture="$here/fixtures/spawn.txt"

rust_replay() {
	: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_spawn_hw,server_layout}"
	if [[ ${ENGINE_STORAGE:-0} == 1 ]]; then flags+=(-DENGINE_STORAGE); fi
	if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
		flags+=(-DVM_CALLBACKS -I"$engine/rust")
		VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
		export VM_HOST_CHECK
	fi
	cc "${flags[@]}" "${ieee[@]}" -O2 "$here/gen_fixtures.c" -DSV_SPAWN_HW_LAYOUT "$engine/rust/tests/server_layout.c" \
		"${extra[@]}" "$RUST_LIB" "$gc" -lm -o "$OUT/spawn" || return 2
	export REPLAY_LIMIT=$LIMIT REPLAY_CASES=${1:-3000}
	local args=(--release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/replay-target")
	cargo test "${args[@]}" --no-run || return 2
	if ! cargo test "${args[@]}" -- --show-output 2>&1 | tee "$OUT/replay.log"; then
		if [[ -n ${HARNESS_MISMATCH_EXIT:-} ]] && grep -q 'frozen mismatch' "$OUT/replay.log"; then
			return 42
		fi
		return 1
	fi
	grep -Fxq 'test replay_spawn ... ok' "$OUT/replay.log"
}
