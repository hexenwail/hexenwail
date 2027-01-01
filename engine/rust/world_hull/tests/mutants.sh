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
	h2) features=world_hull ;;
	hw) features=world_hull,world_trace_hw ;;
	*) echo 'expected VARIANT=h2 or hw' >&2; exit 2 ;;
esac
if [[ ${1:-} == -- ]]; then shift; fi
if (( $# == 0 )); then
	# shellcheck source=engine/rust/world_hull/tests/build.sh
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
	     { (( status == 101 )) && grep -Fxq 'test world_hull_records ... FAILED' "$OUT/replay.log" &&
	       grep -Eq '^(MISMATCH |COVERAGE: |assertion .* failed: hull record |HexenWorld has no pentacle)' "$OUT/replay.log"; }; then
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
both|box-plane|world_trace|maxs[i] - mover_mins[i];|maxs[i] - mover_maxs[i];
both|box-child|world_trace|let side = i & 1;|let side = (i + 1) & 1;
both|push-type|world_hull|!= MOVETYPE_PUSH as f32|> MOVETYPE_PUSH as f32
both|explicit-hull|world_hull|cvt_c(hull_field - 1.0);|cvt_c(hull_field - 1.0).max(0);
both|point-width|world_hull|if size[0] < 3.0 {|if size[0] <= 3.0 {
both|half-height|world_hull|size[2] <= 28.0 {|size[2] < 28.0 {
h2|pentacle-width|world_hull|size[0] <= 8.0|size[0] < 8.0
hw|pentacle-in-hw|world_hull|false;|true;
h2|monster-x|world_hull|store(0, 0.0);|store(0, 1.0);
both|fatal-text|world_hull|c"SOLID_BSP with a non bsp model"|c"SOLID_BSP with a non brush model"
MUTANTS
