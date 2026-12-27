#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
here=$(cd "$here/../../tests" && pwd)
rust_root=$(cd "$here/../.." && pwd)
engine=$(cd "$rust_root/.." && pwd)
root=$(cd "$engine/.." && pwd)
mode=$1
shift
mkdir -p "$OUT"
VARIANT=${VARIANT:-h2}
[[ $VARIANT == h2 ]]
libs=()
original=()
if [[ $mode == original ]]; then original=(-DORIGINAL); fi
if [[ $mode == replay ]]; then libs+=("${RUST_LIB:?}"); fi
[ "$VARIANT" = h2 ] || { echo "error: VARIANT must be h2 (this slice is Hexen II's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
if [[ $mode == replay && ${VM_CALLBACKS:-0} == 1 ]]; then
	INCS+=(-DVM_CALLBACKS)
fi
fixture=sv_main_spawn_h2.c
WARN=(-ffunction-sections -fdata-sections -Wall -Wno-unused-function -Wno-comment)
SECT=(-ffunction-sections -fdata-sections)
LIMIT=${HARNESS_TIMEOUT:-900}

config_defs() { # config
	case "$1" in
		serveronly) echo "-DSERVERONLY" ;;
		glquake) echo "-DGLQUAKE -DSDLQUAKE" ;;
		websoft) echo "-DWEBQUAKE -DWEBSOFT -DSDLQUAKE" ;;
	esac
}

build() { # dir config ref-cflags...
	local dir=$1 config=$2; shift 2
	local defs
	read -r -a defs <<<"$(config_defs "$config")"
	mkdir -p "$OUT/$dir"
	local ref=()
	if [[ $mode == original ]]; then ref=("$OUT/$dir/c_ref.o"); fi
	# HARNESS_REUSE_OBJECTS=1 (spawn_mutants.sh): the C objects do not
	# depend on the Rust, so a mutant only needs the link
	if [ "${HARNESS_REUSE_OBJECTS:-0}" != 1 ] || [ ! -f "$OUT/$dir/qsnprint.o" ]; then
	if [[ $mode == original ]]; then
			cc "${INCS[@]}" "${defs[@]}" "${WARN[@]}" "${original[@]}" "${SECT[@]}" "$@" \
				-DSV_SpawnServer=c_SV_SpawnServer \
				-DSV_FIXTURE="\"$here/$fixture\"" \
				-c "$here/c_ref_spawn.c" -o "$OUT/$dir/c_ref.o"
	fi
		local src
		for src in "$rust_root/sv_main_target.c" "$rust_root/sv_main_variadic.c" \
			"$here/spawn_harness.c" "$root/common/strlcpy.c" "$root/common/qsnprint.c"; do
			cc "${INCS[@]}" "${defs[@]}" "${WARN[@]}" "${original[@]}" "${SECT[@]}" -O2 -g \
				-c "$src" -o "$OUT/$dir/$(basename "$src" .c).o"
		done
	fi
	cc "$@" -Wl,--gc-sections -o "$OUT/$dir/spawn_harness" \
		"$OUT/$dir/spawn_harness.o" "${ref[@]}" \
		"$OUT/$dir/sv_main_target.o" "$OUT/$dir/sv_main_variadic.o" \
		"$OUT/$dir/strlcpy.o" "$OUT/$dir/qsnprint.o" "${libs[@]}" -lm
}

run() { # dir
	local status=0
	(cd "$OUT/$1" && timeout -k 10 "$LIMIT" ./spawn_harness) || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness hung (timeout ${LIMIT}s)" >&2
	fi
	return "$status"
}

# The total case count is mostly checklist, title and thresh cases, which
# would meet the gate's floor with no SV_SpawnServer case at all, and gcov
# runs on one config and sees lines, not the false arm of a bare `if`.  So
# every config floors its own spawn cases, each outcome the generator aims
# at, and both arms of each branch the harness counts.
SPAWN_FLOOR=${SPAWN_FLOOR:-1000}
floors() { # config log
	local config=$1 log=$2 line spawn k v arms name t f bad=0
	line=$(grep -m1 '^outcomes: spawn ' "$log" || true)
	spawn=$(sed -n 's/^outcomes: spawn \([0-9]*\) .*/\1/p' <<<"$line")
	if [ -z "$spawn" ] || [ "$spawn" -lt "$SPAWN_FLOOR" ]; then
		echo "FAIL: $config ran ${spawn:-no} SV_SpawnServer cases (floor $SPAWN_FLOOR)" >&2
		bad=1
	fi
	for k in fatal "world missing" changelevel "checklist printed" "upgraded to 21" "to 100"; do
		v=$(sed -n "s/.*[(,] *$k \([0-9]*\)[,)].*/\1/p" <<<"$line")
		if [ -z "$v" ] || [ "$v" -lt 1 ]; then
			echo "FAIL: $config outcome '$k' is ${v:-missing}; the generator must reach it" >&2
			bad=1
		fi
	done
	arms=$(grep -m1 '^ *arms (taken/not):' "$log" | sed 's/^ *arms (taken\/not)://' || true)
	[ -n "$arms" ] || { echo "FAIL: $config printed no arm counts" >&2; bad=1; }
	# shellcheck disable=SC2086  # word pairs: name taken/not
	set -- $arms
	while [ $# -ge 2 ]; do
		name=$1; t=${2%/*}; f=${2#*/}; shift 2
		if [ "$t" -lt 1 ] || [ "$f" -lt 1 ]; then
			echo "FAIL: $config branch '$name' ran $t taken / $f not taken; both must run" >&2
			bad=1
		fi
	done
	[ "$bad" -eq 0 ] || exit 1
	echo "floors: $config -- $spawn spawn cases, every outcome and both arms of every counted branch"
}

for config in ${SPAWN_CONFIGS:-serveronly glquake websoft}; do
    build "$config" "$config" -O2 -g
    if [[ $mode == replay ]]; then continue; fi
    run "$config" >"$OUT/$config.log" 2>&1 || { tail -15 "$OUT/$config.log"; exit 1; }
    floors "$config" "$OUT/$config.log"
    grep '^record ' "$OUT/$config.log" >"$OUT/$config.txt"
done
if [[ $mode == replay ]]; then exit 0; fi
	build cov glquake -O0 -g --coverage
run cov >"$OUT/cov.log" 2>&1 || { tail -15 "$OUT/cov.log"; exit 1; }
grep '^record ' "$OUT/cov.log" >"$OUT/cov.txt"
cmp "$OUT/cov.txt" "$OUT/glquake.txt"
	(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null 2>&1) || true
	gcov_file="$OUT/cov/$fixture.gcov"
	[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the harness never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	echo "coverage: every executable line of $fixture ran ($lines)"
