#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

if [[ $# -gt 1 || ( $# == 1 && $1 != --check ) ]]; then echo "usage: $0 [--check]" >&2; exit 2; fi
if [[ -z ${VARIANT:-} ]]; then
	for v in h2 hw; do VARIANT=$v bash "$0" "$@"; done
	exit 0
fi
# shellcheck source=engine/rust/world_trace/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"

# Compare IEEE C to the engine-flags build only for diagnostics, never as
# part of the contract. The instrumented pass needs just the IEEE build.
fast=(-DSV_HullPointContents=f_SV_HullPointContents
      -DSV_RecursiveHullCheck=f_SV_RecursiveHullCheck
      -DWackyBugFixer=f_WackyBugFixer)
cc "${flags[@]}" -O2 -DNDEBUG=1 -ffast-math -fomit-frame-pointer "${fast[@]}" \
	-DWT_FIXTURE="\"$here/$fixture\"" -c "$here/c_ref.c" -o "$OUT/fast.o"
cc "${flags[@]}" -O2 -DWT_FIXTURE="\"$here/$fixture\"" -c "$here/c_ref.c" -o "$OUT/ieee.o"
cc "${flags[@]}" -O2 -DFAST "$here/gen_fixtures.c" "$OUT/ieee.o" "$OUT/fast.o" -lm -o "$OUT/opt"
timeout -k 10 "$LIMIT" "$OUT/opt" >"$OUT/records"

mkdir -p "$OUT/cov"
rm -f "$OUT/cov/c_ref.gcda" "$OUT/cov/$fixture.gcov"
cc "${flags[@]}" -O0 -g --coverage -DWT_FIXTURE="\"$here/$fixture\"" \
	-c "$here/c_ref.c" -o "$OUT/cov/c_ref.o"
cc "${flags[@]}" -O2 "$here/gen_fixtures.c" "$OUT/cov/c_ref.o" -lgcov -lm -o "$OUT/cov/generate"
timeout -k 10 "$LIMIT" "$OUT/cov/generate" >"$OUT/cov/records"
diff -u "$OUT/records" "$OUT/cov/records"
(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null)
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
# gcov marks a line that never ran "#####" (and "=====" for one reached only
# through an exceptional path); a "-" line has no code.
#
# One line is exempt, by its exact text, because no input reaches it: the
# clamp's `else if (frac > 1) frac = 1;`.  With side 0 (t1 >= 0 > t2) the
# denominator fl(t1 - t2) is >= t1, so (t1 - DIST_EPSILON)/den < 1.  With
# side 1 (t1 < 0 <= t2), t1 is representable and the exact t1 - t2 is <= t1,
# so round-to-nearest gives den <= t1 < 0; then either the numerator
# t1 + DIST_EPSILON is positive and frac < 0, or |t1 + DIST_EPSILON| < |t1|
# <= |den| and frac < 1.  Rounding the double quotient to float can reach 1.0,
# never pass it, and NaN fails both comparisons.  Each original has the line
# once, and the exemption must match it exactly once, so it cannot hide
# anything else.
dead_line=$'\t\tfrac = 1;'
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
exempt=$(printf '%s\n' "$unrun" | awk -F: -v d="$dead_line" '{ t = $0; sub(/^[^:]*:[^:]*:/, "", t); if (t == d) n++ } END { print n + 0 }')
if [ "$exempt" -gt 1 ]; then
	echo "FAIL: the dead-clamp exemption matched $exempt lines of $fixture; expected at most 1" >&2
	exit 1
fi
unrun=$(printf '%s\n' "$unrun" | awk -v d="$dead_line" '{ t = $0; sub(/^[^:]*:[^:]*:/, "", t); if (t != d && $0 != "") print }')
if [ -n "$unrun" ]; then
	echo "FAIL: lines of $fixture the generator never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines), except $exempt: the unreachable frac > 1 clamp"

(( lines > 0 )) || { echo "FAIL: empty coverage of $fixture" >&2; exit 1; }
file="$here/fixtures/$VARIANT.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$file" "$OUT/records"
else
	mkdir -p "$here/fixtures"
	cp "$OUT/records" "$file"
fi
