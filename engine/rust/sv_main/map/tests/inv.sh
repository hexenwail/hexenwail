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
CASES=${HARNESS_CASES:-}
INCS=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DSERVERONLY)
fixture=sv_main_inv_h2.c

rename() { # prefix
	local s
	for s in SV_ParseWorldspawnSky SV_ClientInventoryPage INV_UpdateExItem \
		SV_GetLevelname SV_SaveSpawnparms INV_WritePage SV_LoadInventory \
		INV_SavePages; do
		printf -- '-D%s=%s%s ' "$s" "$1" "$s"
	done
}
# -Wno-comment: quakefs.h:175's "gfx/env/*_rt" inside a comment.
WARN=(-ffunction-sections -fdata-sections -Wall -Wno-unused-function -Wno-comment)
# Per run (the plain one and the coverage one).  A stuck child no longer
# waits for this: the harness's own watchdog reports it within 2 minutes.
# This bounds a run that is merely slow.  On CI (CI is set by GitHub
# Actions), 300 s is ~3x a normal run there (the whole inv part, both runs
# and the builds, takes 170-220 s), and a runner slower than that is sick,
# as the one behind run 47340071751 was; failing at 300 s costs 5 minutes,
# not 15.  Elsewhere 900 s, as before: a shared developer machine under load
# runs this several times slower than CI with nothing wrong (#483 measured
# 1326 s with the CPUs 2x oversubscribed; set HARNESS_TIMEOUT for that).
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 300 || echo 900)}

# COM_Parse and com_token, verbatim from common.c: from the com_token
# definition to the end of the function after it.  The anchors are checked,
# so a move in common.c fails here rather than testing something else.
com_parse="$OUT/com_parse.c"
{
	echo '#include "quakedef.h"'
	awk '/^char[ \t]+com_token\[1024\];$/ {p = 1} p {print} p && /^}$/ {exit}' \
		"$engine/h2shared/common.c"
} >"$com_parse"
grep -q '^const char \*COM_Parse (const char \*data)$' "$com_parse" &&
	[ "$(grep -c '^}$' "$com_parse")" -eq 1 ] || {
	echo "FAIL: could not extract COM_Parse from engine/h2shared/common.c" >&2
	exit 1
}

build() { # name cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	local ref=()
	if [[ $mode == original ]]; then ref=("$OUT/$name/c_ref.o"); fi
	if [[ $mode == original ]]; then
		# shellcheck disable=SC2046  # rename's words are meant to split
		# -Wno-unused-variable: the verbatim INV_UpdateExItem declares an unused j
		cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -Wno-unused-variable "$@" $(rename c_) \
			-ftrivial-auto-var-init=zero \
			-DSV_FIXTURE="\"$here/$fixture\"" \
			-c "$here/c_ref_inv.c" -o "$OUT/$name/c_ref.o"
	fi
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g -DCOM_Parse=real_COM_Parse \
		-c "$com_parse" -o "$OUT/$name/com_parse.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g -Dq_strlcpy=real_q_strlcpy \
		-c "$root/common/strlcpy.c" -o "$OUT/$name/strlcpy.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g \
		-ffunction-sections -fdata-sections -c "$rust_root/sv_main_target.c" -o "$OUT/$name/sv_main_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g \
		-c "$here/inv_harness.c" -o "$OUT/$name/inv_harness.o"
	cc "$@" -o "$OUT/$name/inv_harness" "$OUT/$name/inv_harness.o" \
		"${ref[@]}" "$OUT/$name/com_parse.o" "$OUT/$name/strlcpy.o" \
		"$OUT/$name/world_target.o" "$OUT/$name/sv_main_target.o" \
		"${libs[@]}" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# USR2, not TERM: the harness prints where it is and its backtrace, and
	# timeout sends it to the whole process group, so a live child does too.
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 -s USR2 "$LIMIT" ./inv_harness $CASES) || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

# After a failed run: how far it got, and the hang report's backtrace frames
# resolved to function and line (backtrace_symbols_fd prints only
# inv_harness(+0xOFFSET) for the harness's own static functions; each is a
# return address, so the call is the byte before it).
explain() { # dir log
	local last off
	last=$(grep '^progress:' "$2" | tail -1 || true)
	echo "FAIL: last progress line: ${last:-none (still in the directed cases)}" >&2
	grep -o 'inv_harness(+0x[0-9a-f]*)' "$2" | sed 's/.*(+\(0x[0-9a-f]*\))/\1/' | awk '!seen[$0]++' |
		while read -r off; do
			echo "FAIL: hang: frame +$off: $(addr2line -f -i -C -p -e "$1/inv_harness" \
				"$(printf '0x%x' $((off - 1)))" 2>/dev/null | tr '\n' ' ')" >&2
		done || true
}

# The watchdog and the timeout report, proved on this build before they are
# needed: HARNESS_SELFTEST_HANG stalls every child in finish_child, after it
# has disarmed its own timers -- where only the parent can still end it.
selftest() { # dir
	local log="$1/selftest.log" status=0
	(cd "$1" && HARNESS_SELFTEST_HANG=1 HARNESS_CHILD_WALL_S=2 timeout -k 5 60 ./inv_harness 0) \
		>"$log" 2>&1 || status=$?
	if [ "$status" -ne 1 ] ||
		! grep -q '^FAIL: hang: case 0 (load totals, kind load, C side): the child (pid [0-9]*) has not exited 2 s after its fork$' "$log" ||
		! grep -q '^FAIL: hang:   state . -> ., CPU ticks [0-9]* -> [0-9]* over 1 s (' "$log" ||
		! grep -q '^FAIL: hang: child pid [0-9]*, case 0 (load totals, kind load, C side), .* backtrace:$' "$log" ||
		! grep -q '^FAIL: hang:   .*(pause+0x' "$log"; then
		echo "FAIL: watchdog self-test: a stuck child was not reported (exit $status)" >&2
		sed 's/^/  /' "$log" >&2
		exit 1
	fi
	log="$1/selftest-timeout.log" status=0
	(cd "$1" && HARNESS_SELFTEST_HANG=1 HARNESS_CHILD_WALL_S=100 timeout -k 5 -s USR2 3 ./inv_harness 0) \
		>"$log" 2>&1 || status=$?
	if [ "$status" -ne 124 ] ||
		! grep -q '^FAIL: hang: parent pid [0-9]*, case 0 (load totals, kind load, C side), .* backtrace:$' "$log" ||
		! grep -q '^FAIL: hang: child pid [0-9]*, case 0 (load totals, kind load, C side), .* backtrace:$' "$log"; then
		echo "FAIL: watchdog self-test: the timeout's USR2 did not report both processes (exit $status)" >&2
		sed 's/^/  /' "$log" >&2
		exit 1
	fi
	echo "watchdog: a stuck child is reported, with its backtrace, and so is a timed-out run"
}

build opt -O2 -g
if [[ $mode == replay ]]; then exit 0; fi
if [[ $mode == original && ${1:-} != --smoke ]]; then selftest "$OUT/opt"; fi
run "$OUT/opt" >"$OUT/opt.log" 2>&1 || {
    tail -15 "$OUT/opt.log" >&2
    explain "$OUT/opt" "$OUT/opt.log"
    exit 1
}
grep '^record ' "$OUT/opt.log" >"$OUT/inv.txt"
floor() { # kind column minimum
	local n
	n=$(awk -v k="$1" -v c="$2" '$1 == k && NF == 6 {print $c}' "$OUT/opt.log")
	[ -n "$n" ] && [ "$n" -ge "$3" ] || {
		echo "FAIL: outcome floor: $1 column $2 is ${n:-missing}, need >= $3" >&2
		exit 1
	}
}
if [ "${1:-}" = --smoke ]; then
	floor roundtrip 2 1
	floor load 2 1
	floor load 3 1
	floor load 4 1
	floor load 5 1
	exit 0
fi
for kind in sky page update levelname spawnparms writepage load savepages roundtrip; do
	floor "$kind" 2 100
done
floor load 3 100	# Host_Error: a bad page count
floor load 4 100	# the C overruns item_id[], the port refuses
floor load 5 100	# EOF inside a line: the C loops, the port refuses
floor update 6 3	# INV_UpdateExItem's spin, on both sides
build cov -O0 -g --coverage
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || { tail -15 "$OUT/cov.log"; exit 1; }
grep '^record ' "$OUT/cov.log" >"$OUT/cov.txt"
cmp "$OUT/cov.txt" "$OUT/inv.txt"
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
