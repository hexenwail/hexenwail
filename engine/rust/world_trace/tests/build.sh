#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust_root=$(cd "$here/../.." && pwd)
engine=$(cd "$rust_root/.." && pwd)
root=$(cd "$engine/.." && pwd)
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
LIMIT=${HARNESS_TIMEOUT:-600}
# fixture is read by gen_fixtures.sh after sourcing this file.
# shellcheck disable=SC2034
case "$VARIANT" in
	h2)
		INCS=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$root/common")
		CDEFS=(-DSERVERONLY)
		fixture=world_trace_h2.c ;;
	hw)
		# hwsv's include order: hexenworld/server, hexenworld/shared, h2shared, common.
		INCS=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
		      -I"$engine/h2shared" -I"$root/common")
		CDEFS=(-DH2W -DSERVERONLY -DWT_HW)
		fixture=world_trace_hw.c ;;
	*) echo "error: VARIANT must be h2 or hw" >&2; exit 2 ;;
esac

flags=("${INCS[@]}" "${CDEFS[@]}" -Wall)

# The generator never supplies a symbol to the replay executable.
run_replay() {
	local test
	cc "${flags[@]}" -DREPLAY -O2 "$here/gen_fixtures.c" "${RUST_LIB:?set RUST_LIB}" \
		-lm -o "$OUT/replay" || return 2
	VARIANT=$VARIANT WORLD_DRIVER="$OUT/replay" HARNESS_TIMEOUT=$LIMIT \
		cargo test --offline --release --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/target" \
		-- --test-threads=1 --show-output | tee "$OUT/replay.log" || return $?
	for test in world_trace_records box_grid; do
		grep -Fxq "test $test ... ok" "$OUT/replay.log" || { echo "FAIL: missing $test" >&2; return 2; }
	done
	echo 'RESULT: PASS'
}
