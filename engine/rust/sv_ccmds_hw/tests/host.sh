#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Shared test build flags. No oracle objects enter the replay executable.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export OUT
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
ieee=(-fno-fast-math -ffp-contract=off)
strings=("$engine/../common/strlcpy.c" "$engine/../common/strlcat.c" "$engine/../common/qsnprint.c")
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 900 || echo 600)}

prepare_replay() {
	if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
		flags+=(-DVM_CALLBACKS -I"$engine/rust")
		VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
		export VM_HOST_CHECK
	fi
	cc "${flags[@]}" "${ieee[@]}" -O2 -c "$here/replay_host.c" -o "$OUT/replay_host.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 -c -DSV_CCMDS_HW_LAYOUT "$engine/rust/tests/server_layout.c" -o "$OUT/target.o"
	if [[ -z ${HARNESS_SKIP_BENCH+x} ]]; then
		timeout -k 10 "$LIMIT" "$OUT/opt/generate" --bench >"$OUT/cpu"
	fi
}

run_replay() {
	local status=0
	cc "${flags[@]}" "${ieee[@]}" -O2 "$OUT/replay_host.o" "$OUT/target.o" "${strings[@]}" \
		"$RUST_LIB" "$gc" -lm -ldl -o "$OUT/replay_host" || return 2
	rm -f "$OUT/mismatch"
	CCMDS_LIMIT=$LIMIT CCMDS_SEEDS=${1:-6000} cargo test --release --offline -j1 \
		--manifest-path "$here/../Cargo.toml" --target-dir "$OUT/replay-target" --test replay -- --nocapture \
		>"$OUT/replay.log" 2>&1 || status=$?
	cat "$OUT/replay.log"
	if [[ -s $OUT/mismatch ]]; then
		if [[ -n ${HARNESS_DUMP:-} ]]; then
			for host in "$OUT/opt/generate" "$OUT/replay_host"; do
				timeout -k 10 "$LIMIT" "$host" --dump "$(<"$OUT/mismatch")" || return 2
			done
		fi
		if [[ -n ${HARNESS_MISMATCH_EXIT+x} ]]; then return 42; fi
	fi
	((status == 0)) || return "$status"
	grep -Fxq 'test operator_commands ... ok' "$OUT/replay.log" || return 2
	echo 'RESULT: PASS'
}
