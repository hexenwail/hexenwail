#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

if [[ $# -gt 1 || ( $# == 1 && $1 != --check ) ]]; then echo "usage: $0 [--check]" >&2; exit 2; fi
if [[ -z ${VARIANT:-} ]]; then
	for v in h2 hw; do VARIANT=$v bash "$0" "$@"; done
	exit 0
fi
# shellcheck source=engine/rust/world_hull/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"

# Compare IEEE C to the engine-flags build only for diagnostics, never as
# part of the contract. The instrumented pass needs just the IEEE build.
fast=(-DSV_InitBoxHull=f_SV_InitBoxHull
      -DSV_HullForBox=f_SV_HullForBox
      -DSV_HullForEntity=f_SV_HullForEntity
      -Dbox_hull=f_box_hull
      -Dbox_clipnodes=f_box_clipnodes
      -Dbox_planes=f_box_planes)
cc "${flags[@]}" -O2 -DNDEBUG=1 -ffast-math -fomit-frame-pointer "${fast[@]}" \
	-DWT_FIXTURE="\"$here/$fixture\"" -c "$here/c_ref.c" -o "$OUT/fast.o"
cc "${flags[@]}" -O2 -DWT_FIXTURE="\"$here/$fixture\"" -c "$here/c_ref.c" -o "$OUT/ieee.o"
cc "${flags[@]}" -O2 -DFAST "$here/gen_fixtures.c" "$rust_root/world_target.c" "$OUT/ieee.o" "$OUT/fast.o" -lm -o "$OUT/opt"
timeout -k 10 "$LIMIT" "$OUT/opt" >"$OUT/records"

mkdir -p "$OUT/cov"
rm -f "$OUT/cov/c_ref.gcda" "$OUT/cov/$fixture.gcov"
cc "${flags[@]}" -O0 -g --coverage -DWT_FIXTURE="\"$here/$fixture\"" \
	-c "$here/c_ref.c" -o "$OUT/cov/c_ref.o"
cc "${flags[@]}" -O2 "$here/gen_fixtures.c" "$rust_root/world_target.c" "$OUT/cov/c_ref.o" -lgcov -lm -o "$OUT/cov/generate"
timeout -k 10 "$LIMIT" "$OUT/cov/generate" >"$OUT/cov/records"
diff -u "$OUT/records" "$OUT/cov/records"
(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null)
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }

# Two lines are exempt, by position, because no input reaches them: the body
# of SV_HullForEntity's `if (!hull)`, the Con_Printf and the hulls[0]
# assignment after it.  hull is &model->hulls[idx] with model already checked
# non-null, and the address of an array element is never null -- C does not
# let pointer arithmetic produce one, and GCC deletes the branch at -O2.  They
# are found from the Con_Printf's text, which must occur exactly once, so the
# exemption cannot drift onto other lines; the hulls[0] line after it is the
# one other `hull = &model->hulls[0];` in the function, the point-hull rule,
# which must run and is not exempt.
anchor='Con_Printf ("ERROR: hull %d is null.\n", idx);'
mapfile -t at < <(grep -nF -- "$anchor" "$here/$fixture" | cut -d: -f1)
if [ "${#at[@]}" -ne 1 ]; then
	echo "FAIL: the exemption anchor occurs ${#at[@]} times in $fixture; expected 1" >&2
	exit 1
fi
dead=("${at[0]}" "$((at[0] + 1))")
[ "$(sed -n "${dead[1]}p" "$here/$fixture" | tr -d '\t ')" = 'hull=&model->hulls[0];' ] || {
	echo "FAIL: the line after the anchor in $fixture is not the null branch's hulls[0]" >&2
	exit 1
}
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: -v a="${dead[0]}" -v b="${dead[1]}" \
	'{ n = $2 + 0; if (n != a && n != b) print }' || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of $fixture the generator never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines), except the 2 of the unreachable null-hull branch"

(( lines > 0 )) || { echo "FAIL: empty coverage of $fixture" >&2; exit 1; }
file="$here/fixtures/$VARIANT.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$file" "$OUT/records"
else
	mkdir -p "$here/fixtures"
	cp "$OUT/records" "$file"
fi
