#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Area-tree tests share the target ABI and build recipe, never an oracle binary.
set -euo pipefail
here=$1
mode=$2
shift 2
port=$(basename "$(dirname "$here")")
rust=$(cd "$here/../.." && pwd)
engine=$(dirname "$rust")
if [[ $mode == generate && -z ${VARIANT:-} ]]; then
	for variant in h2 hw; do VARIANT=$variant bash "$0" "$here" generate "$@"; done
	exit
fi
flags=(-Wall -O2 -ffp-contract=off -DSERVERONLY -I"$engine/h2shared" -I"$engine/../common" -I"$rust")
case $port in
	world_link) deps=world_hull,link_ops ;;
	world_move) deps=world_link ;;
	*) exit 2 ;;
esac
case ${VARIANT:-} in
	h2) flags+=(-I"$engine/hexen2") ;;
	hw) flags+=(-DH2W -DWT_HW -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared")
		deps+=,world_trace_hw ;;
	*) echo 'set VARIANT=h2 or hw' >&2; exit 2 ;;
esac
original=${port}_$VARIANT.c
fixture=$here/fixtures/$VARIANT.txt
mkdir -p "${OUT:-${TMPDIR:-/tmp}}"
work=$(mktemp -d "${OUT:-${TMPDIR:-/tmp}}/area.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
limit=${HARNESS_TIMEOUT:-600}

if [[ $mode == replay ]]; then
	case ${1:-} in
		'') bash "$here/gen_fixtures.sh" --check ;;
		--mutant) ;;
		*) exit 2 ;;
	esac
	if [[ ${VM_CALLBACKS:-0} == 1 ]]; then flags+=(-DVM_CALLBACKS); fi
	cc "${flags[@]}" "$here/scenarios.c" "$rust/world_target.c" "${RUST_LIB:?}" -lm -o "$work/run" || exit 2
	test=(cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "${OUT:-$work}/cargo" --test replay)
	"${test[@]}" --no-run || exit 2
	export AREA_RUN="$work/run" HARNESS_TIMEOUT=$limit
	if ! "${test[@]}" -- --nocapture 2>&1 | tee "$work/log"; then
		grep -q '^test result: FAILED' "$work/log" || exit 2
		exit 1
	fi
	grep -qx "test ${port}_records ... ok" "$work/log" || exit 2
	echo 'RESULT: PASS'
	exit
fi

# Build just the former shared callees. No Rust implementation of the port
# under audit is enabled. Only the C original is instrumented for coverage.
cargo build --quiet --release --offline --manifest-path "$rust/Cargo.toml" \
	--target-dir "$work/deps" --features "$deps"
cc "${flags[@]}" -DGENERATE -c "$here/scenarios.c" -o "$work/scenarios.o"
cc "${flags[@]}" -c "$rust/world_target.c" -o "$work/target.o"
for kind in opt cov; do
	options=(-O2)
	if [[ $kind == cov ]]; then options=(-O0 --coverage); fi
	cc "${flags[@]}" "${options[@]}" -DWT_FIXTURE="\"$here/$original\"" \
		-c "$here/c_ref.c" -o "$work/c_ref.o"
	cc "${options[@]}" "$work/"{scenarios,target,c_ref}.o "$work/deps/release/libengine_rs.a" -lm -o "$work/$kind"
done
# Keep the original parallel coverage pass (or opt in to serial execution).
if [[ ${HARNESS_SERIAL:-0} == 1 ]]; then
	timeout -k 10 "$limit" "$work/opt" >"$work/opt.txt"
	timeout -k 10 "$limit" "$work/cov" >"$work/cov.txt"
else
	timeout -k 10 "$limit" "$work/cov" >"$work/cov.txt" &
	cov=$!
	status=0
	timeout -k 10 "$limit" "$work/opt" >"$work/opt.txt" || status=$?
	wait "$cov"
	if [[ $status != 0 ]]; then exit "$status"; fi
fi
diff -u "$work/opt.txt" "$work/cov.txt"
(cd "$work" && gcov -o . c_ref.o >/dev/null)
report=$work/$original.gcov
exempt=0
if [[ $port == world_link ]]; then
	# The cursor is static and never assigned. Its guarded store is unreachable.
	anchor='*sv_link_prev = ent->area.prev;'
	mapfile -t at < <(grep -nF -- "$anchor" "$here/$original" | cut -d: -f1)
	if [[ ${#at[@]} != 1 ]] || grep -nE 'sv_link_prev[[:space:]]*=[^=]' "$here/$original" | grep -vF -- "$anchor"; then
		echo "FAIL: $original changed the sv_link_prev proof" >&2; exit 1
	fi
	exempt=${at[0]}
fi
awk -F: -v exempt="$exempt" '/^ *(#####|=====):/ && $2+0 != exempt {print; bad=1} END {exit bad}' "$report"
lines=$(grep -cE '^ *[0-9]+\*?:' "$report")
echo "coverage: $original: $lines executed lines (exempt line $exempt; 0 means none)"
case ${1:-} in
	--check) diff -u "$fixture" "$work/opt.txt" ;;
	'') mkdir -p "$here/fixtures"; cp "$work/opt.txt" "$fixture"; wc -lc "$fixture" ;;
	*) exit 2 ;;
esac
