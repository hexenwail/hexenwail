#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice I2 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_i2.c (hexenworld/server/sv_main.c's server init:
#               SV_Callback_Serverinfo, SV_InitLocal and SV_Init), -DH2W
#               -DSERVERONLY as hwsv compiled it, against an archive built
#               with sv_main_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers.  Every C file is
# compiled with SOURCE_DATE_EPOCH pinned, as nix pins it for the engine, so
# the C original's "Exe: " __TIME__ " " __DATE__ and the stamp
# sv_main_hw_target.c compiles for the Rust are the same bytes.  The C
# original goes in twice, through c_ref_i2.c: as plain IEEE C, which the
# Rust must match byte for byte, and with the engine's -O2 -ffast-math,
# whose differences from it are counted; the only float arithmetic is the
# heap line's division, so any difference fails the run.  The run is
# repeated with the IEEE copy built --coverage, where every executable line
# of the original must run.  Both runs are under a timeout.
#
# HARNESS_CASES sets the case count (default 200000); HARNESS_SKIP_COVERAGE=1
# skips the coverage pass (the mutation runs).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
rust_root="$(cd "$here/../.." && pwd)"
engine="$(cd "$rust_root/.." && pwd)"
root="$(cd "$engine/.." && pwd)"

VARIANT="${VARIANT:-hw}"
RUST_LIB="${RUST_LIB:?set RUST_LIB to the archive built with sv_main_hw}"
OUT="${OUT:-$(mktemp -d)}"
CASES="${HARNESS_CASES:-}"
mkdir -p "$OUT"
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = hw ] || { echo "error: VARIANT must be hw (this slice is HexenWorld's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
      -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DH2W -DSERVERONLY)
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	CDEFS+=(-DVM_CALLBACKS)
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
fixture=sv_main_hw_i2.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}
# 2026-01-02 03:04:05 UTC: any fixed time does; this one has no zero to
# hide a swapped field behind.
export SOURCE_DATE_EPOCH=1767323045

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DREF_PREFIX=c_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_i2.c" -o "$OUT/$name/c_ref_i2.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DREF_PREFIX=f_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_i2.c" -o "$OUT/$name/f_ref_i2.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/i2_harness.c" -o "$OUT/$name/i2_harness.o"
	cc "$@" -o "$OUT/$name/i2_harness" "$OUT/$name/i2_harness.o" \
		"$OUT/$name/c_ref_i2.o" "$OUT/$name/f_ref_i2.o" \
		"$OUT/$name/sv_main_hw_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./i2_harness $CASES) || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== $VARIANT: the C original against the Rust archive =="
build opt -O2 -g
status=0
run "$OUT/opt" 2>&1 | tee "$OUT/opt.log" || status=$?
[ "$status" -eq 0 ] || exit 1

# Each way the calls can go must have been compared, not merely be possible.
# The floors are a fraction of what the default run reaches; a mutation run
# with fewer cases skips them.
floor() { # outcome minimum
	local n
	n=$(sed -n 's/^outcomes:.* '"$1"'=\([0-9]*\).*/\1/p' "$OUT/opt.log")
	[ -n "$n" ] && [ "$n" -ge "$2" ] || {
		echo "FAIL: outcome floor: $1 is ${n:-missing}, need >= $2" >&2
		exit 1
	}
}
if [ -z "$CASES" ]; then
	# -protocol: none, each accepted value, a refused one (a switch among
	# them), last with no value, twice, behind NULL entries
	floor proto_none 47000
	floor proto_25 25000
	floor proto_26 25000
	floor proto_100 25000
	floor proto_bad 42000
	floor proto_switch 8900
	floor proto_last 4100
	floor proto_twice 26800
	floor proto_nulls 17000
	# -developer on (once and twice) and off
	floor dev_on 90000
	floor dev_off 80000
	floor dev_twice 16800
	# how SV_Init ends: Sys_Error on the protocol, the map fallback taken
	# (and bringing a map up), not needed, SV_Error with no map, returned
	floor fatal 34000
	floor fallback 37000
	floor fallback_spawned 9300
	floor no_fallback 98000
	floor sv_error 27800
	floor returned 107000
	# "*version" refused by a full svs.info; a heap size of 0, negative or
	# INT_MAX
	floor version_refused 49000
	floor heap_odd 12200
	# the serverinfo callbacks: called, the value stored or refused, called
	# on a cvar named as a star key (refused), the broadcast
	floor callback 810000
	floor callback_set 170000
	floor callback_refused 640000
	floor callback_star 100000
	floor broadcast 780000
	# the callees changing what the code reads after them
	floor stub_mutate 1240000
fi
# -ffast-math may move nothing: the heap line's division is by a power of
# two.
grep -qE '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in 0 of [0-9]+ cases$' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_i2.o >/dev/null 2>&1) || true
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of $fixture the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines), no exemptions"

echo "RESULT: PASS"
