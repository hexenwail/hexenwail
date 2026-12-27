#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Freeze all #1171 commands from C alone, or audit the committed records.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=engine/rust/sv_ccmds_hw/tests/host.sh
source "$here/host.sh"
[[ $# == 0 || ($# == 1 && $1 == --check) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
fixture=$here/fixtures/commands.txt

build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "$@" -c "$here/original.c" -o "$dir/original.o"
	cc "${flags[@]}" -O2 -ffast-math -DSV_InitOperatorCommands=f_SV_InitOperatorCommands \
		-c "$here/original.c" -o "$dir/fastmath.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 "$here/gen_fixtures.c" "${strings[@]}" \
		"$dir/original.o" "$dir/fastmath.o" "$@" "$gc" -lm -ldl -o "$dir/generate"
}

run() { # dir args...
	local dir=$1 status=0; shift
	(cd "$dir" && timeout -k 10 "$LIMIT" ./generate "$@") || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== sv_ccmds_hw: hwsv C audit =="
build opt -O2
run "$OUT/opt" >"$OUT/commands.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$fixture" "$OUT/commands.txt"
else
	cp "$OUT/commands.txt" "$fixture"
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== sv_ccmds_hw: the same cases with C line coverage =="
rm -f "$OUT/cov/original.gcda" "$OUT/cov/original.c.gcov"
build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
status=0
HARNESS_FASTMATH=0 run "$OUT/cov" >"$OUT/cov/commands.txt" 2>"$OUT/cov.log" || status=$?
[ "$status" -eq 0 ] || { tail -20 "$OUT/cov.log" >&2; exit 1; }
diff -u "$fixture" "$OUT/cov/commands.txt"
(cd "$OUT/cov" && gcov -o . original.o >/dev/null)
gcov_file=$OUT/cov/original.c.gcov
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no original.c.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of original.c the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
((lines > 0)) || { echo "FAIL: no C coverage data" >&2; exit 1; }
echo "coverage: every executable line of original.c ran ($lines), no exemptions"
echo "RESULT: PASS"
