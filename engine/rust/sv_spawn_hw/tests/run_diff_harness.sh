#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Build the sv_spawn_hw differential harness (#1136) and run it.
#
# RUST_LIB names the archive built with --features sv_spawn_hw.  original.c
# (through c_ref.c) goes in twice: as plain IEEE C (c_), which the Rust must
# match byte for byte, and with the engine's -O2 -ffast-math (f_), whose
# differences are only counted and must all come from NaN fixtures (see
# sv_spawn_hw.rs).  The run is then repeated with the IEEE copy built
# --coverage, where every executable line of original.c must run.
#
# An optional first argument sets the seed count (default 3000);
# HARNESS_SKIP_COVERAGE=1 skips the coverage pass (spawn_mutants.sh).
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_spawn_hw}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	flags+=(-DVM_CALLBACKS -I"$engine/rust")
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
ieee=(-fno-fast-math -ffp-contract=off)
rename() { # prefix
	for symbol in SV_ModelIndex SV_FlushSignon SV_CreateBaseline SV_GetLevelname \
		      SV_SaveSpawnparms SV_CalcPHS SV_SpawnServer SV_CalcPHSDoor SV_CreateBaselineDoor; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 400)}

build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "$@" "${c_names[@]}" -c "$here/c_ref.c" -o "$dir/c_ref.o"
	# The engine's own flags for this C (engine/CMakeLists.txt).
	cc "${flags[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/c_ref.c" -o "$dir/fastmath.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 "$here/diff_harness.c" "$engine/rust/sv_spawn_hw_target.c" \
		"$engine/../common/strlcpy.c" "$engine/../common/qsnprint.c" \
		"$dir/c_ref.o" "$dir/fastmath.o" "$RUST_LIB" "$@" "$gc" -lm -o "$dir/sv_spawn_hw_diff"
}

run() { # dir args...
	local dir=$1 status=0; shift
	(cd "$dir" && timeout -k 10 "$LIMIT" ./sv_spawn_hw_diff "$@") || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== sv_spawn_hw: $VARIANT =="
build opt -O2
run "$OUT/opt" "$@"

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== sv_spawn_hw: the same cases with C line coverage =="
build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
status=0
HARNESS_FASTMATH=0 HARNESS_SKIP_BENCH=1 run "$OUT/cov" "$@" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null 2>&1) || true
gcov_file=$OUT/cov/original.c.gcov
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no original.c.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
# The one exemption: SV_ModelIndex's last `return i;', after an if whose two
# conditions are exactly the two ways its loop can end without returning.
# SV_Error does not return, so no input reaches it (dead in the C too).
dead=$(awk '/model %s not precached/ { getline; getline; print NR; exit }' "$here/original.c")
if [ -z "$dead" ] || ! sed -n "${dead}p" "$here/original.c" | grep -qx $'\treturn i;'; then
	echo "FAIL: the exempt line of original.c moved" >&2
	exit 1
fi
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | grep -vE "^ *#####: *$dead:" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of original.c the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of original.c ran ($lines) but the dead line $dead"
echo "RESULT: PASS"
