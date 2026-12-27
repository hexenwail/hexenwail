#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Freeze the C monster code against the existing production world primitives.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
rust_root="$(cd "$here/../.." && pwd)"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
base=${OUT:-$tmp}
mkdir -p "$base"
base=$(cd "$base" && pwd)
export VARIANT OUT
limit=${HARNESS_TIMEOUT:-600}

generate() {
	bash "$here/build.sh" "$1" || return
	timeout -k 10 "$limit" "$OUT/$1/movement" >"$OUT/$1/records"
}

cov_pass() {
	generate cov
	(cd "$OUT/cov" && gcov -o . original.o >/dev/null)
	gcov_file="$OUT/cov/$fixture.gcov"
	[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }

	# Hexen II's original has one line no input reaches, exempt by position: the
	# FL_HUNTFACE `dz +=' in SV_movestep's flier branch.  The branch is entered
	# only when `!((int)ent->v.flags & FL_HUNTFACE)'; nothing between that test
	# and the line writes the flags (a VectorAdd into neworg and pointer reads);
	# `(int)' of the same stored float gives the same int both times, and for
	# NaN or out-of-range flags x86 gives INT_MIN, which has bit 16 clear.  The
	# C's own comment calls the line "utterly broken".
	#
	# The proof is about exact text, so the text is pinned: the span from the
	# flier test's first line to the exempt line, hashed.  An edit anywhere in it
	# -- a flags store, a `||', different nesting -- fails here until someone
	# re-reads the proof and re-pins the hash.  The fixture is a verbatim move of
	# engine/hexen2/sv_move.c, so this span is not expected to change.
	exempt=()
	if [ "$VARIANT" = h2 ]; then
		anchor='dz += PROG_TO_EDICT(ent->v.enemy)->v.view_ofs[2];'
		mapfile -t at < <(grep -nF -- "$anchor" "$here/$fixture" | cut -d: -f1)
		mapfile -t test_at < <(grep -nF -- 'if ( ((int)ent->v.flags & (FL_SWIM|FL_FLY))' "$here/$fixture" | cut -d: -f1)
		if [ "${#at[@]}" -ne 1 ] || [ "${#test_at[@]}" -ne 1 ]; then
			echo "FAIL: the exemption anchors occur ${#at[@]}/${#test_at[@]} times in $fixture; expected 1/1" >&2
			exit 1
		fi
		span_sha=$(sed -n "${test_at[0]},${at[0]}p" "$here/$fixture" | sha256sum | cut -d' ' -f1)
		if [ "$span_sha" != d1bb66cf22cd74a7700d4ab6a769133f6fcb8c7dbe51045027166540cc72d80f ]; then
			echo "FAIL: the text between $fixture's flier test and the exempt FL_HUNTFACE line changed (sha256 $span_sha); re-check the proof above and re-pin" >&2
			exit 1
		fi
		exempt=("${at[0]}")
	fi
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: -v a="${exempt[0]:-0}" '{ if ($2 + 0 != a) print }' || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the harness never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	if [ "${#exempt[@]}" -gt 0 ]; then
		grep -qE "^ *#####: *${exempt[0]}:" "$gcov_file" || {
			echo "FAIL: the exempt line ${exempt[0]} of $fixture ran; the proof is wrong, drop the exemption" >&2
			exit 1
		}
		echo "coverage: every executable line of $fixture ran ($lines), except the unreachable FL_HUNTFACE dz line"
	else
		echo "coverage: every executable line of $fixture ran ($lines)"
	fi
}

case ${1:-} in
	''|--check) ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
variants=(h2 hw)
if [[ -n ${VARIANT:-} ]]; then variants=("$VARIANT"); fi
for VARIANT in "${variants[@]}"; do
	features=world_move,vm_callbacks
	case $VARIANT in
		h2) ;;
		hw) features+=,world_trace_hw ;;
		*) echo 'VARIANT must be h2 or hw' >&2; exit 2 ;;
	esac
	fixture=sv_move_$VARIANT.c
	OUT=$base/generator-$VARIANT
	mkdir -p "$OUT"
	cargo build --release --offline --manifest-path "$rust_root/Cargo.toml" \
		--features "$features" --target-dir "$OUT/world"
	# Do not reuse a gcov profile from a previous audit.
	rm -f "$OUT/cov/original.gcda"
	if [[ ${HARNESS_SERIAL:-0} == 1 ]]; then
		generate opt
		cov_pass
	else
		cov_pass >"$OUT/cov.log" 2>&1 &
		pid=$!
		status=0
		(generate opt) || status=$?
		wait "$pid" || status=$?
		cat "$OUT/cov.log"
		[[ $status == 0 ]] || exit "$status"
	fi
	diff -u "$OUT/opt/records" "$OUT/cov/records"
	expect=$here/fixtures/$VARIANT.txt
	if [[ ${1:-} == --check ]]; then
		diff -u "$expect" "$OUT/opt/records"
	else
		cp "$OUT/opt/records" "$expect"
	fi
done
