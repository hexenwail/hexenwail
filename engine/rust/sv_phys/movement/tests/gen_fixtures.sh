#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Regenerate or audit walk and movetype records. PORT and VARIANT select a
# slice; VM_CALLBACKS selects the alternate no-callback input stream.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
source_dir=$(cd "$here/../../tests" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case ${1:-} in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac

coverage() {
	local fixture=sv_phys_${port}_$VARIANT.c gcov_file unrun lines span_sha e
	local -a exempt from to
	(cd "$work" && gcov -o . c_ref.o >/dev/null)
	gcov_file="$work/$fixture.gcov"
	[[ -s $gcov_file ]] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; exit 1; }

	# One line of Hexen II's original is exempt, by position, and it is NOT
	# unreachable, only out of reach: the wrap of SV_Physics' walk counter,
	# `walks = 1;', which runs once 2^31 frames have passed (about a year at
	# 72 Hz).  The counter is a function-local static, which nothing outside
	# SV_Physics can set, so no harness reaches it short of running that many
	# frames.  The Rust's wrap (sv_phys_move.rs) is the same constant, read
	# against this text.
	#
	# The block is pinned by sha256: an edit to it fails here until someone
	# re-reads this and re-pins.
	exempt=()
	if [[ $port == move && $VARIANT == h2 ]]; then
		mapfile -t from < <(grep -nF -- 'static unsigned int	walks;' "$source_dir/$fixture" | cut -d: -f1)
		mapfile -t to < <(grep -nF -- 'sv_physics_walk = (int) walks;' "$source_dir/$fixture" | cut -d: -f1)
		if [ "${#from[@]}" -ne 1 ] || [ "${#to[@]}" -ne 1 ]; then
			echo "FAIL: $fixture no longer has the walk counter block this exemption is about" >&2
			exit 1
		fi
		span_sha=$(sed -n "${from[0]},${to[0]}p" "$source_dir/$fixture" | sha256sum | cut -d' ' -f1)
		if [ "$span_sha" != a27acead213066540fd52b0358f51522f2b8de34e4beb4e9d8fa5f785468f5c1 ]; then
			echo "FAIL: the walk counter block in $fixture changed (sha256 $span_sha); re-read the exemption and re-pin" >&2
			exit 1
		fi
		exempt=("$((to[0] - 1))")
		[ "$(sed -n "${exempt[0]}p" "$source_dir/$fixture" | tr -d '\t ' | cut -c1-10)" = 'walks=1;/*' ] || {
			echo "FAIL: the exempt line of $fixture is not the walk counter's wrap" >&2
			exit 1
		}
	fi
	unrun=$(awk -F: -v list=" ${exempt[*]} " '/^ *(#####|=====):/ && !index(list, " " ($2 + 0) " ")' "$gcov_file")
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the harness never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file")
	for e in "${exempt[@]}"; do
		grep -qE "^ *#####: *$e:" "$gcov_file" || {
			echo "FAIL: the exempt line $e of $fixture ran; the proof is wrong, drop the exemption" >&2
			exit 1
		}
	done
	if [ "${#exempt[@]}" -gt 0 ]; then
		echo "coverage: every executable line of $fixture ran ($lines), except the walk counter's wrap at 2^31 frames"
	else
		echo "coverage: every executable line of $fixture ran ($lines)"
	fi
}

variants=(h2 hw)
callbacks=(1 0)
if [[ -n ${VARIANT:-} ]]; then variants=("$VARIANT"); fi
if [[ -n ${VM_CALLBACKS:-} ]]; then callbacks=("$VM_CALLBACKS"); fi
export VARIANT VM_CALLBACKS
for port in ${PORT:-walk move}; do
	for VARIANT in "${variants[@]}"; do
		for VM_CALLBACKS in "${callbacks[@]}"; do
			# Only movetype's script changes the inputs without callbacks.
			if [[ $port == walk && $VM_CALLBACKS == 0 && ${#callbacks[@]} == 2 ]]; then continue; fi
			file="$here/fixtures/${port}_$VARIANT"
			if [[ $port == move && $VM_CALLBACKS == 0 ]]; then file+=_plain; fi
			rm -f "$work/c_ref.gcda"
			"$here/native.sh" "$port" "$work" generate
			timeout -k 10 "${HARNESS_TIMEOUT:-600}" "$work/generate" >"$work/output"
			coverage
			if [[ ${1:-} == --check ]]; then
				diff -u "$file.txt" "$work/output"
			else
				mkdir -p "$here/fixtures"
				cp "$work/output" "$file.txt"
			fi
		done
	done
done
