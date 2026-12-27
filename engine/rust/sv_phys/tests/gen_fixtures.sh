#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Generate or --check both slices and variants, optionally filtered by PORT
# and VARIANT. The reference archive stops at the layer below the C original.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust_root=$(cd "$here/../.." && pwd)
engine=$(cd "$rust_root/.." && pwd)

settings() {
    flags=(-Wall -ffp-contract=off -DSERVERONLY -DVM_CALLBACKS
           -I"$engine/h2shared" -I"$engine/../common" -I"$rust_root")
    case $PORT in
        sv_phys) slice=base; lower=world_move ;;
        sv_phys_push) slice=push; lower=sv_phys ;;
        *) echo 'expected PORT=sv_phys or sv_phys_push' >&2; exit 2 ;;
    esac
    case $VARIANT in
        h2) flags=(-I"$engine/hexen2" "${flags[@]}") ;;
        hw) flags=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
                   -DH2W -DSV_HW "${flags[@]}"); lower+=,world_trace_hw ;;
        *) echo 'expected VARIANT=h2 or hw' >&2; exit 2 ;;
    esac
    fixture=sv_phys_${slice}_$VARIANT.c
    sources=("$here/gen_$slice.c" "$rust_root/world_target.c" "$rust_root/phys_target.c")
}

base_coverage() {
	# Two lines are exempt, by position, because no input reaches them: the body
	# of SV_FlyMove's `if (numplanes >= MAX_CLIP_PLANES)' ("this shouldn't
	# really happen").  numbumps is 4, so the loop body runs at most four times;
	# numplanes starts at 0, is only ever reset to 0 or incremented once per
	# pass (the one `numplanes++', after the guard), so at the guard it is at
	# most 3, and MAX_CLIP_PLANES is 5.
	#
	# The proof is about exact text, so the text is pinned: the span from
	# `numbumps = 4;' through the guard's body, hashed per fixture, plus the
	# facts outside it -- MAX_CLIP_PLANES is 5, and numplanes is written three
	# times in all: two resets to 0 and one `numplanes++', after the guard.  An edit fails here until someone re-reads the proof and
	# re-pins.  The fixtures are verbatim moves, so this is not expected to
	# change.
	case "$VARIANT" in
		h2) want_sha=217e999b2aab77d4a9952864167e23befc0f589502446ed8d310d06e643de7dc ;;
		hw) want_sha=f1b3a1898cc2fe7b516542e2e442a3090e396b13e7ebd716f28b29e412713da6 ;;
	esac
	mapfile -t from < <(grep -nF -- 'numbumps = 4;' "$here/$fixture" | cut -d: -f1)
	mapfile -t guard < <(grep -nF -- 'if (numplanes >= MAX_CLIP_PLANES)' "$here/$fixture" | cut -d: -f1)
	mapfile -t inc < <(grep -nF -- 'numplanes++' "$here/$fixture" | cut -d: -f1)
	# every write to numplanes in the fixture: the two resets and the increment
	mapfile -t writes < <(grep -nE 'numplanes[[:space:]]*(\+\+|--|[-+*/|&^]?=[^=])' "$here/$fixture" | cut -d: -f1)
	resets=$(grep -cE 'numplanes[[:space:]]*=[[:space:]]*0;' "$here/$fixture" || true)
	if [ "${#from[@]}" -ne 1 ] || [ "${#guard[@]}" -ne 1 ] || [ "${#inc[@]}" -ne 1 ] ||
	   [ "${#writes[@]}" -ne 3 ] || [ "$resets" -ne 2 ] ||
	   [ "${inc[0]}" -le "$((guard[0] + 4))" ] ||
	   ! grep -qE '^#define[[:space:]]+MAX_CLIP_PLANES[[:space:]]+5$' "$here/$fixture"; then
		echo "FAIL: $fixture no longer has the shape the MAX_CLIP_PLANES proof rests on" >&2
		exit 1
	fi
	span_sha=$(sed -n "${from[0]},$((guard[0] + 4))p" "$here/$fixture" | sha256sum | cut -d' ' -f1)
	if [ "$span_sha" != "$want_sha" ]; then
		echo "FAIL: SV_FlyMove's text up to the MAX_CLIP_PLANES guard changed in $fixture (sha256 $span_sha); re-check the proof above and re-pin" >&2
		exit 1
	fi
	exempt=("$((guard[0] + 2))" "$((guard[0] + 3))")
	if [ "$(sed -n "${exempt[0]}p" "$here/$fixture" | tr -d '\t ')" != 'VectorClear(ent->v.velocity);' ] ||
	   [ "$(sed -n "${exempt[1]}p" "$here/$fixture" | tr -d '\t ')" != 'return3;' ]; then
		echo "FAIL: the exempt lines of $fixture are not the guard's VectorClear and return 3" >&2
		exit 1
	fi
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: -v a="${exempt[0]}" -v b="${exempt[1]}" '{ n = $2 + 0; if (n != a && n != b) print }' || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the harness never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	for e in "${exempt[@]}"; do
		grep -qE "^ *#####: *$e:" "$gcov_file" || {
			echo "FAIL: the exempt line $e of $fixture ran; the proof is wrong, drop the exemption" >&2
			exit 1
		}
	done
	echo "coverage: every executable line of $fixture ran ($lines), except the unreachable MAX_CLIP_PLANES guard (2 lines)"
}

push_coverage() {
	# Lines exempt because no input reaches them: the bodies of the live
	# SV_PushRotate's three compiled `for (i = 0; i < slaves_moved; i++)' loops
	# (a fourth sits in its `#   if 0' debug dump, which gcov does not count).  The block
	# that would fill the slave list is commented out, so slaves_moved is set to
	# 0 and never written again: the loops run no times.
	#
	# Checked, not assumed, on every run:
	#   - the live SV_PushRotate (the one headed "NEW"; the other is #if 0) is
	#     pinned by sha256, so any edit to it fails here until the proof is
	#     re-read and re-pinned;
	#   - in that function with its comments stripped (cc -fpreprocessed), the
	#     only write to slaves_moved is `slaves_moved = 0;';
	#   - every exempt line lies inside one of those three loops' bodies, found
	#     by brace matching from the `for' line, and is a line gcov never ran.
	# The fixtures are verbatim moves, so the pin is not expected to change.
	case "$VARIANT" in
		h2) want_sha=a27db8319db7ef517a0b6ce19c6f6eacb90f5f313490d20f27b6882b4fb42d18 ;;
		hw) want_sha=4b65c4ca02688f16abe9029732ac60f66f3567764a62cf4810fe8f44b9e26a7d ;;
	esac
	fn_from=$(awk '/^SV_PushRotate$/ { getline n; if (n == "NEW") { print NR; exit } }' "$here/$fixture")
	[ -n "$fn_from" ] || { echo "FAIL: cannot find the live SV_PushRotate in $fixture" >&2; exit 1; }
	fn_to=$(awk -v a="$fn_from" 'NR > a && /^}$/ { print NR; exit }' "$here/$fixture")
	span_sha=$(sed -n "${fn_from},${fn_to}p" "$here/$fixture" | sha256sum | cut -d' ' -f1)
	if [ "$span_sha" != "$want_sha" ]; then
		echo "FAIL: the live SV_PushRotate in $fixture changed (sha256 $span_sha); re-check the slaves_moved proof and re-pin" >&2
		exit 1
	fi
	slave_writes=$(sed -n "${fn_from},${fn_to}p" "$here/$fixture" | cc -fpreprocessed -E -P -x c - 2>/dev/null |
		grep -E 'slaves_moved[[:space:]]*(\+\+|--|[-+*/|&^]?=[^=])' | tr -d '\t ' || true)
	if [ "$slave_writes" != 'slaves_moved=0;' ]; then
		echo "FAIL: slaves_moved is written other than once to 0 in $fixture's SV_PushRotate: $slave_writes" >&2
		exit 1
	fi
	# the lines inside the three loops' bodies
	mapfile -t loop_lines < <(awk -v a="$fn_from" -v b="$fn_to" '
		NR < a || NR > b { next }
		inloop { depth += gsub(/\{/, "{"); depth -= gsub(/\}/, "}"); if (NR > start) print NR; if (depth <= 0 && seen) inloop = 0; if (depth > 0) seen = 1; next }
		/for \(i = 0; i < slaves_moved; i\+\+\)/ { inloop = 1; start = NR; depth = 0; seen = 0; nloops++ }
		END { if (nloops != 4) print "LOOPS " nloops }' "$here/$fixture")
	if [ "${#loop_lines[@]}" -eq 0 ] || printf '%s\n' "${loop_lines[@]}" | grep -q '^LOOPS'; then
		echo "FAIL: $fixture's SV_PushRotate does not have the four slaves_moved loops (three compiled, one under #if 0) the proof is about" >&2
		exit 1
	fi
	mapfile -t exempt < <(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: '{ print $2 + 0 }' |
		grep -Fxf <(printf '%s\n' "${loop_lines[@]}") || true)
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: -v list=" ${exempt[*]} " '{ n = $2 + 0; if (index(list, " " n " ") == 0) print }' || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the harness never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	for e in "${exempt[@]}"; do
		grep -qE "^ *#####: *$e:" "$gcov_file" || {
			echo "FAIL: the exempt line $e of $fixture ran; the proof is wrong, drop the exemption" >&2
			exit 1
		}
	done
	echo "coverage: every executable line of $fixture ran ($lines), except the ${#exempt[@]} in SV_PushRotate's empty slave loops"
}

generate() {
    settings
    local key=${slice}_$VARIANT
    local tmp=$work/$key
    local records=$here/fixtures/$key.txt
    mkdir -p "$tmp"
    cargo build --release --offline --manifest-path "$rust_root/Cargo.toml" \
        --target-dir "$work/lower" --features "$lower,vm_callbacks"
    local lib=$work/lower/release/libengine_rs.a
    local objects=() file obj
    for file in "${sources[@]}"; do
        obj=$tmp/$(basename "${file%.c}").o
        cc "${flags[@]}" -O2 -DORIGINAL -c "$file" -o "$obj"
        objects+=("$obj")
    done
    # Run optimized IEEE C and independently prove all reachable lines under
    # gcov. A fresh directory prevents old .gcda counts masking a regression.
    local ref=("${flags[@]}" -DSV_FIXTURE="\"$here/$fixture\"" -c "$here/c_ref.c")
    cc "${ref[@]}" -O2 -o "$tmp/opt.o"
    cc "${objects[@]}" "$tmp/opt.o" "$lib" -lm -o "$tmp/gen"
    timeout -k 10 "${HARNESS_TIMEOUT:-600}" "$tmp/gen" >"$tmp/opt.txt"
    cc "${ref[@]}" -O0 -g --coverage -o "$tmp/c_ref.o"
    cc --coverage "${objects[@]}" "$tmp/c_ref.o" "$lib" -lm -o "$tmp/cov"
    timeout -k 10 "${HARNESS_TIMEOUT:-600}" "$tmp/cov" >"$tmp/cov.txt"
    diff -u "$tmp/opt.txt" "$tmp/cov.txt"
    (cd "$tmp" && gcov -o . c_ref.o >/dev/null)
    local gcov_file=$tmp/$fixture.gcov
    [[ -s $gcov_file ]] || { echo "FAIL: missing $fixture.gcov" >&2; exit 1; }
    "${slice}_coverage"
    if [[ $mode == --check ]]; then
        diff -u "$records" "$tmp/opt.txt"
    else
        cp "$tmp/opt.txt" "$records"
        wc -lc "$records"
    fi
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    mode=${1:-}
    [[ $mode == --check || -z $mode ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    variants=("${VARIANT:-h2}")
    ports=("${PORT:-sv_phys}")
    if [[ -z ${VARIANT:-} ]]; then variants+=(hw); fi
    if [[ -z ${PORT:-} ]]; then ports+=(sv_phys_push); fi
    for VARIANT in "${variants[@]}"; do
        for PORT in "${ports[@]}"; do
            generate
        done
    done
fi
