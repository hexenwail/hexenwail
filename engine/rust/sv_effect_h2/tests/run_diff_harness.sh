#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Build the sv_effect_h2 differential harness (#1152) and run it.
#
# RUST_LIB names the archive built with --features sv_effect_h2.  VARIANT is
# client (hexenwail's headers, -DGLQUAKE) or h2ded (-DSERVERONLY): the two
# ways the engine compiled engine/hexen2/sv_effect.c.  original.c goes in
# twice: as plain IEEE C (c_), which the Rust must match byte for byte, and
# with the engine's -O2 -ffast-math (f_), whose differences are only counted
# and must all come from NaN fixtures (see sv_effect_h2.rs).  Both copies are
# compiled with -ftrivial-auto-var-init=zero, so SV_LoadEffects' `u`, read
# before any fscanf assigns it when the first chunk's %u fails to scan, is
# the port's 0 rather than an unspecified value.  The run is then repeated
# with the IEEE copy built --coverage, where every executable line of
# original.c must run.
#
# An optional first argument sets the seed count (default 3000);
# HARNESS_SKIP_COVERAGE=1 skips the coverage pass (effect_mutants.sh).
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_effect_h2}"
case ${VARIANT:-} in
	client) variant=(-DGLQUAKE) ;;
	h2ded) variant=(-DSERVERONLY) ;;
	*) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=("${variant[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -Wall -Wno-unused-function -Wno-unused-result -ffunction-sections -fdata-sections)
ieee=(-fno-fast-math -ffp-contract=off)
oracle=(-ftrivial-auto-var-init=zero)
rename() { # prefix
	for symbol in SV_ParseEffect SV_UpdateEffects SV_SaveEffects SV_LoadLightstyles SV_LoadEffects; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 900)}

build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "${oracle[@]}" "$@" "${c_names[@]}" -c "$here/original.c" -o "$dir/original.o"
	# The engine's own flags for this C (engine/CMakeLists.txt).
	cc "${flags[@]}" "${oracle[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$dir/fastmath.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 -c "$engine/rust/sv_effect_h2_target.c" -o "$dir/target.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 "$@" -c "$here/diff_harness.c" -o "$dir/diff_harness.o"
	cc "$dir/diff_harness.o" "$dir/target.o" "$dir/original.o" "$dir/fastmath.o" \
		"$RUST_LIB" "$@" "$gc" -lm -ldl -o "$dir/sv_effect_h2_diff"
}

run() { # dir args...
	local dir=$1 status=0; shift
	(cd "$dir" && timeout -k 10 "$LIMIT" ./sv_effect_h2_diff "$@") || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== sv_effect_h2: $VARIANT =="
build opt -O2
run "$OUT/opt" "$@"

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== sv_effect_h2: $VARIANT, the same cases with C line coverage =="
build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
status=0
HARNESS_FASTMATH=0 HARNESS_SKIP_BENCH=1 run "$OUT/cov" "$@" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . original.o >/dev/null 2>&1) || true
gcov_file=$OUT/cov/original.c.gcov
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no original.c.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
# The one exemption: SV_SendEffect's second `default:` and its PR_RunError,
# the second of the file's three "bad type" PR_RunErrors.  The first switch
# accepts exactly the types the second handles, PR_RunError does not return,
# and the type cannot change between the two, so no input reaches it (dead
# in the C too; sv_effect_h2.rs keeps the arm).
dead=$(awk '/PR_RunError \("%s: bad type", __thisfunc__\);/ { if (++n == 2) { print NR; exit } }' "$here/original.c")
send_end=$(grep -n '^void SV_UpdateEffects (sizebuf_t \*sb)$' "$here/original.c" | cut -d: -f1)
first_ce=$(awk '/MSG_WriteByte \(sb, sv.Effects\[idx\].type\);/ { print NR; exit }' "$here/original.c")
if [ -z "$dead" ] || [ -z "$send_end" ] || [ -z "$first_ce" ] ||
	[ "$dead" -le "$first_ce" ] || [ "$dead" -ge "$send_end" ] ||
	! sed -n "$((dead - 1))p" "$here/original.c" | grep -qx $'\t\tdefault:'; then
	echo "FAIL: the exempt lines of original.c moved" >&2
	exit 1
fi
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | grep -vE "^ *#####: *($((dead - 1))|$dead):" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of original.c the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of original.c ran ($lines) but the dead lines $((dead - 1))-$dead"
echo "RESULT: PASS"
