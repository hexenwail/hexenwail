#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice I1 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_i1.c (hexenworld/server/sv_main.c's master
#               heartbeat, final message, shutdown and network init:
#               SV_Shutdown, SV_FinalMessage, Master_Heartbeat,
#               Master_Shutdown and SV_InitNet), -DH2W -DSERVERONLY as hwsv
#               compiled it, against an archive built with sv_main_hw, as
#               hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and the real
# common/qsnprint.c.  q_snprintf and fclose are wrapped
# (-Wl,--wrap=q_snprintf,--wrap=fclose): Master_Heartbeat's q_snprintf is
# recorded on both sides, and SV_Shutdown closes no real file.  The C
# original goes in twice, through c_ref_i1.c: as plain IEEE C, which the
# Rust must match byte for byte, and with the engine's -O2 -ffast-math,
# whose differences from it are counted; the only float arithmetic is
# Master_Heartbeat's time test, so one in a case whose times are all finite
# fails the run.  The run is repeated with the IEEE copy built --coverage,
# where every executable line of the original must run.  Both runs are
# under a timeout.
#
# HARNESS_CASES sets the case count (default 200000); HARNESS_SKIP_COVERAGE=1
# skips the coverage pass (the mutation runs).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
rust_root="$(cd "$here/../.." && pwd)"
engine="$(cd "$rust_root/.." && pwd)"
root="$(cd "$engine/.." && pwd)"

VARIANT="${VARIANT:-hw}"
RUST_LIB="${RUST_LIB:?set RUST_LIB to the archive built with sv_main_hw}"
OUT="${OUT:-$(mktemp -d)}"
CASES="${HARNESS_CASES:-}"
mkdir -p "$OUT"
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = hw ] || { echo "error: VARIANT must be hw (this slice is HexenWorld's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
      -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DH2W -DSERVERONLY)
fixture=sv_main_hw_i1.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DREF_PREFIX=c_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_i1.c" -o "$OUT/$name/c_ref_i1.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DREF_PREFIX=f_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_i1.c" -o "$OUT/$name/f_ref_i1.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/i1_harness.c" -o "$OUT/$name/i1_harness.o"
	cc "$@" -o "$OUT/$name/i1_harness" "$OUT/$name/i1_harness.o" \
		"$OUT/$name/c_ref_i1.o" "$OUT/$name/f_ref_i1.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=q_snprintf -Wl,--wrap=fclose
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./i1_harness $CASES) || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== $VARIANT: the C original against the Rust archive =="
build opt -O2 -g
status=0
run "$OUT/opt" 2>&1 | tee "$OUT/opt.log" || status=$?
[ "$status" -eq 0 ] || exit 1

# Each way the calls can go must have been compared, not merely be possible.
# The floors are a fraction of what the default run reaches; a mutation run
# with fewer cases skips them.
floor() { # outcome minimum
	local n
	n=$(sed -n 's/^outcomes:.* '"$1"'=\([0-9]*\).*/\1/p' "$OUT/opt.log")
	[ -n "$n" ] && [ "$n" -ge "$2" ] || {
		echo "FAIL: outcome floor: $1 is ${n:-missing}, need >= $2" >&2
		exit 1
	}
}
if [ -z "$CASES" ]; then
	# the heartbeat: due, early, exactly HEARTBEAT_SECONDS late, a NaN or an
	# infinity, sent to masters, the sequence at INT_MAX, a client state
	# outside the enum, due at once after SV_InitNet
	floor heartbeat 127000
	floor hb_due 83000
	floor hb_early 44000
	floor hb_at 20000
	floor hb_odd 2900
	floor hb_sent 186000
	floor hb_seq_wrap 9700
	floor hb_odd_state 77000
	floor hb_after_init 20000
	# the final message: NULL, too long for net_message, the overflow fatal
	# and allowed, sent to every client whose state is cs_spawned or above
	# as GCC compares it (unsigned: a negative state is above)
	floor final 127000
	floor final_null 12800
	floor final_long 13000
	floor final_fatal 12800
	floor final_overflowed 410
	floor transmit 1830000
	floor transmit_odd 300000
	# the shutdown: the masters told, sv_logfile, sv_fraglogfile or both
	# open
	floor shutdown 127000
	floor sd_sent 277000
	floor sd_log 24000
	floor sd_frag 39000
	floor sd_both 24000
	# the network init: -port with a value, last with none, a word, twice,
	# behind NULL arguments
	floor initnet 126000
	floor port_arg 67000
	floor port_last 21900
	floor port_word 32500
	floor port_twice 19000
	floor port_nulls 17600
	# the callees changing what the C reads after them
	floor stub_mutate 1000000
fi
# -ffast-math may move only the heartbeat's time test, and only with a NaN
# or an infinity in it.
grep -qE '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in [0-9]+ of [0-9]+ cases \(0 of them with every time finite\)' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C in a case whose times are all finite" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_i1.o >/dev/null 2>&1) || true
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of $fixture the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines), no exemptions"

echo "RESULT: PASS"
