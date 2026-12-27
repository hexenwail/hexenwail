#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared hwsv build settings. No C reference object enters the replay host.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust_root=$(cd "$here/../../.." && pwd)
engine=$(cd "$rust_root/.." && pwd)
root=$(cd "$engine/.." && pwd)
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export OUT
export SOURCE_DATE_EPOCH=1767323045 # 2026-01-02 03:04:05 UTC, same banner for both builds
export MASTER_LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
	-I"$engine/h2shared" -I"$root/common" -I"$rust_root" -Wall -Wno-comment -Wno-unused-function
	-ffunction-sections -fdata-sections -fwrapv)
link=(-lm "-Wl,--gc-sections")
case ${part:-} in
	i1) link+=("-Wl,--wrap=q_snprintf" "-Wl,--wrap=fclose") ;;
	i2) link+=(-ldl) ;;
	*) echo 'expected i1 or i2' >&2; exit 2 ;;
esac

compile_host() {
	local mode=$1 opts=()
	if [[ $mode == generate ]]; then
		opts+=(-DGENERATE)
	elif [[ $part == i2 ]]; then
		opts+=(-DVM_CALLBACKS)
		VM_HOST_CHECK=$(bash "$root/scripts/build-vm-disposition.sh" "$OUT" hwsv)
		export VM_HOST_CHECK
	fi
	cc "${flags[@]}" -O2 "${opts[@]}" -c "$here/$part.c" -o "$OUT/host.o"
	cc "${flags[@]}" -O2 -c "$rust_root/sv_main_hw_target.c" -o "$OUT/target.o"
	objects=("$OUT/host.o" "$OUT/target.o")
	if [[ $part == i1 ]]; then
		cc "${flags[@]}" -O2 -c "$root/common/qsnprint.c" -o "$OUT/qsnprint.o"
		objects+=("$OUT/qsnprint.o")
	fi
}

run_replay() {
	local status=0
	cc "${objects[@]}" "$RUST_LIB" "${link[@]}" -o "$OUT/replay_host" || return 2
	MASTER_PART=$part cargo test --release --offline --manifest-path "$here/../Cargo.toml" \
		--target-dir "$OUT/replay-target" --test replay -- --show-output --test-threads=1 \
		>"$OUT/replay.log" 2>"$OUT/replay.err" || status=$?
	cat "$OUT/replay.err" "$OUT/replay.log"
	(( status == 0 )) || return "$status"
	grep -Fxq 'test frozen ... ok' "$OUT/replay.log" || return 2
	grep -Fxq 'test properties ... ok' "$OUT/replay.log" || return 2
	echo 'sv_main_hw replay: PASS (200000 cases)'
	echo 'RESULT: PASS'
}
