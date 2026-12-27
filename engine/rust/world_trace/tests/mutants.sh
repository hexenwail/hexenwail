#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Supply the old live runner after -- for the pre-retirement comparison.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
cp -R "$rust"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$rust/../hexenworld" "$work/hexenworld"
ln -s "$rust/mathlib" "$work/rust/mathlib"
export VARIANT=${VARIANT:-h2} VM_CALLBACKS=0 OUT="$work/out" RUST_LIB="$work/target/release/libengine_rs.a"
case $VARIANT in
	h2) features=world_trace ;;
	hw) features=world_trace_hw ;;
	*) echo 'expected VARIANT=h2 or hw' >&2; exit 2 ;;
esac
if [[ ${1:-} == -- ]]; then shift; fi
if (( $# == 0 )); then
	# shellcheck source=engine/rust/world_trace/tests/build.sh
	source "$here/build.sh"
	set -- run_replay
fi

check() {
	local name=$1 status=0
	cargo build -q --release --offline --features "$features" --target-dir "$work/target" \
		--manifest-path "$work/rust/Cargo.toml" || exit 2
	shift
	"$@" >"$work/log" 2>&1 || status=$?
	if [[ $name == baseline ]]; then
		if (( status )) || ! grep -Fxq 'RESULT: PASS' "$work/log"; then
			cat "$work/log" >&2; exit 2
		fi
		grep 'PASS (' "$work/log"
	elif (( status == 0 )); then
		echo "SURVIVED: $name"; exit 1
	elif { (( status == 1 )) && grep -q '^MISMATCH ' "$work/log"; } ||
	     { (( status == 101 )) && grep -Fxq 'test world_trace_records ... FAILED' "$OUT/replay.log" &&
	       grep -Eq '^(MISMATCH |COVERAGE: |assertion .* failed: trace record )' "$OUT/replay.log"; }; then
		echo "killed: $name"
	else
		cat "$work/log" >&2; echo "FAIL: $name: infrastructure failure" >&2; exit 2
	fi
}

check baseline "$@"
while IFS='|' read -r variant name file from to; do
	[[ $variant == both || $variant == "$VARIANT" ]] || continue
	src=src/$file.rs
	FROM=$from TO=$to perl -0pe 's/\Q$ENV{FROM}\E/$ENV{TO}/g == 1 or die "mutant did not match once\n"' \
		"$rust/$src" >"$work/rust/$src"
	check "$name" "$@"
	cp "$rust/$src" "$work/rust/$src"
done <<'MUTANTS'
both|point-on-plane|world_trace|if plane_dist::<Q>(plane, p) < 0.0 {|if plane_dist::<Q>(plane, p) <= 0.0 {
both|split-epsilon|world_trace|DIST_EPSILON: f64 = 0.03125;|DIST_EPSILON: f64 = 0.0;
both|liquid-flag|world_trace|(*trace).inwater = 1;|(*trace).inwater = 0;
both|impact-sign|world_trace|(*trace).plane.dist = -(*plane).dist;|(*trace).plane.dist = (*plane).dist;
both|backup-distance|world_trace|frac = (frac as f64 - 0.1) as f32;|frac = (frac as f64 - 0.2) as f32;
both|backup-log|world_trace|PRINT_DEVEL: c_uint = 2;|PRINT_DEVEL: c_uint = 1;
both|fatal-name|world_trace|CStr = c"SV_HullPointContents";|CStr = c"SV_HullPointContent";
MUTANTS
