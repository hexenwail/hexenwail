#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main extended-inventory/savegame differential harness and run
# it (#469 slice E, unit E1).
# Pass --smoke for PRs: build just this port, run the directed boundary
# cases and a small deterministic sample including save/load round trips.
#
#   VARIANT=h2  sv_main_inv_h2.c (hexen2/sv_main.c's), -DSERVERONLY as h2ded
#               compiles it, against an archive built with sv_main_inv.
#               Hexen II only: HexenWorld's server has its own C
#               SV_GetLevelname and SV_SaveSpawnparms and none of the rest.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/world_target.c and engine/rust/sv_main_target.c with Hexen II's
# headers, the engine's own COM_Parse (extracted from
# engine/h2shared/common.c, below) and common/strlcpy.c's q_strlcpy, each
# renamed so the harness can log the calls around it.  sv_main_target.c is
# compiled sectioned and linked with --gc-sections, as every sv_main runner
# is: it carries every slice's accessors, and this harness defines only the
# globals its own slice's accessors read.
#
# The C original is compiled with -ftrivial-auto-var-init=zero: where
# SV_LoadInventory reads an int no fscanf assigned, the C's value is
# unspecified (its address was taken, so not undefined) and the port's is 0;
# this makes the C's 0 too, so those inputs are compared instead of skipped
# (see sv_main_inv.rs).  For input where every int is assigned before it is
# read, the flag changes nothing.  The run is
# repeated with --coverage, where every line of the original must run, at the
# same time as the plain one (HARNESS_SERIAL=1: after it).  Both runs are
# under a timeout.
#
# A run that does not finish must say where it was.  CI run 47340071751 (job
# 145065508165) spent the whole 900 s and printed nothing past the banner, on
# a runner 6-12x slower than usual at every step before it (cargo 5.0 s
# against 0.7, the shared engine build 365 s against 37), so slow and stuck
# could not be told apart.  Now: the harness prints a progress line every
# 4000 cases; its parent gives each child CHILD_WALL_S (120 s) and reports a
# stuck one with its /proc state and backtrace, then stops; the timeout sends
# SIGUSR2, on which the harness and its live child print where they are and
# their backtraces; explain() resolves those frames to lines.  Both paths are
# self-tested on each build before the real run (a few seconds).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
rust_root="$(cd "$here/../.." && pwd)"
engine="$(cd "$rust_root/.." && pwd)"
root="$(cd "$engine/.." && pwd)"

VARIANT="${VARIANT:-h2}"
OUT="${OUT:-$(mktemp -d)}"
mkdir -p "$OUT"
if [ "${1:-}" = --smoke ]; then
	cargo build --release --offline --manifest-path "$rust_root/Cargo.toml" \
		--target-dir "$OUT/target" --features sv_main_inv
	RUST_LIB="$OUT/target/release/libengine_rs.a"
	CASES=90
else
	RUST_LIB="${RUST_LIB:?set RUST_LIB to the archive built with sv_main_inv}"
	CASES="${HARNESS_CASES:-}"
fi
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = h2 ] || { echo "error: VARIANT must be h2 (this slice is Hexen II's alone)" >&2; exit 2; }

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
WARN=(-Wall -Wno-unused-function -Wno-comment)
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
	# shellcheck disable=SC2046  # rename's words are meant to split
	# -Wno-unused-variable: the verbatim INV_UpdateExItem declares an unused j
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -Wno-unused-variable "$@" $(rename c_) \
		-ftrivial-auto-var-init=zero \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_inv.c" -o "$OUT/$name/c_ref.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g -DCOM_Parse=real_COM_Parse \
		-c "$com_parse" -o "$OUT/$name/com_parse.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g -Dq_strlcpy=real_q_strlcpy \
		-c "$root/common/strlcpy.c" -o "$OUT/$name/strlcpy.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-ffunction-sections -fdata-sections -c "$rust_root/sv_main_target.c" -o "$OUT/$name/sv_main_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/inv_harness.c" -o "$OUT/$name/inv_harness.o"
	cc "$@" -o "$OUT/$name/inv_harness" "$OUT/$name/inv_harness.o" \
		"$OUT/$name/c_ref.o" "$OUT/$name/com_parse.o" "$OUT/$name/strlcpy.o" \
		"$OUT/$name/world_target.o" "$OUT/$name/sv_main_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections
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

cov_pass() {
	echo "== $VARIANT: the same run with C line coverage =="
	build cov -O0 -g --coverage
	# The children use exit(), not _exit(), so libgcov's exit handler dumps
	# and merges the per-process coverage automatically.  Only the line counts
	# are this run's verdict, but a run that hangs or does not finish fails here
	# rather than leaving the counts short.
	status=0
	run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ] || grep -q '^FAIL: hang:' "$OUT/cov.log"; then
		grep '^FAIL' "$OUT/cov.log" >&2 || true
		explain "$OUT/cov" "$OUT/cov.log"
		exit 1
	fi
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
}

# The coverage pass shares no file with the optimized one: its own $OUT/cov
# (objects, .gcda, gcov output, cov.log), and every file a case writes is in
# the harness's own mkdtemp directory.  So by default it runs alongside the
# optimized pass, on a core the single-threaded harness leaves idle, its
# output held in $OUT/cov-pass.log ($OUT/cov.log is its harness's) and
# printed after.  Either pass failing fails the script.  HARNESS_SERIAL=1
# runs it after instead.
cov_pid=
cov_start() {
	[ "${HARNESS_SERIAL:-0}" = 1 ] && return 0
	cov_pass >"$OUT/cov-pass.log" 2>&1 &
	cov_pid=$!
	trap cov_kill EXIT
}
# An early exit takes the coverage pass down too.  The tree is walked, not
# one process group signalled: timeout gives the harness a group of its own.
# Each level is stopped before its children are listed, or a pass still
# compiling (or the harness, forking its next case) makes a child between the
# walk and the kill and that one outlives the script.
cov_kill() {
	local level=$cov_pid all=
	while [ -n "$level" ]; do
		# shellcheck disable=SC2086  # the pid list is meant to split
		kill -STOP ${level//,/ } 2>/dev/null || true
		all="$all,$level"
		level=$(pgrep -d, -P "$level" || true)
	done
	[ -n "$all" ] || return 0
	# shellcheck disable=SC2086  # the pid list is meant to split
	kill ${all//,/ } 2>/dev/null || true
	# shellcheck disable=SC2086  # the pid list is meant to split
	kill -CONT ${all//,/ } 2>/dev/null || true
}
cov_finish() {
	local status=0
	if [ -z "$cov_pid" ]; then
		cov_pass
		return 0
	fi
	wait "$cov_pid" || status=$?
	cov_pid=
	cat "$OUT/cov-pass.log"
	return "$status"
}

[ "${1:-}" = --smoke ] || [ -n "${HARNESS_SKIP_COVERAGE:-}" ] || cov_start

echo "== $VARIANT: the C original against the Rust archive =="
build opt -O2 -g
[ "${1:-}" = --smoke ] || selftest "$OUT/opt"
# stderr too: the hang report's backtraces are written there.  The status is
# caught with ||: under pipefail and errexit a bare failing pipeline ends the
# script on the spot, before anything after it could explain the failure.
status=0
run "$OUT/opt" 2>&1 | tee "$OUT/opt.log" || status=$?
[ "$status" -eq 0 ] || { explain "$OUT/opt" "$OUT/opt.log"; exit 1; }

# Each way a call can end must have been compared, not merely be possible:
# the Host_Error of a bad page count, the undefined-behaviour stop of an
# overlong or EOF-cut item line (the C's stop, the port's Host_Error),
# and INV_UpdateExItem's spin.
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
	echo "RESULT: PASS (savegame smoke)"
	exit 0
fi
for kind in sky page update levelname spawnparms writepage load savepages roundtrip; do
	floor "$kind" 2 100
done
floor load 3 100	# Host_Error: a bad page count
floor load 4 100	# the C overruns item_id[], the port refuses
floor load 5 100	# EOF inside a line: the C loops, the port refuses
floor update 6 3	# INV_UpdateExItem's spin, on both sides

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

cov_finish

echo "RESULT: PASS"
