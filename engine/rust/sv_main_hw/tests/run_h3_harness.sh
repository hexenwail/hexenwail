#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H3 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h3.c (hexenworld/server/sv_main.c's
#               connectionless packet handlers: SV_ConnectionlessPacket,
#               SVC_Ping, SVC_Status, SVC_Log, Rcon_Validate,
#               SVC_RemoteCommand, SV_CheckLog and the rcon_password cvar),
#               -DH2W -DSERVERONLY as hwsv compiled it, against an archive
#               built with sv_main_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and the real
# common/qsnprint.c (q_snprintf, which SVC_Log calls; the link wraps it to
# log each call).  The C original goes
# in twice, through c_ref_h3.c: as plain IEEE C, which the Rust must match
# byte for byte, and with the engine's -O2 -ffast-math, whose differences
# from it are counted.  Those may come only from a NaN, an infinity or a
# time difference past the int range (SV_CheckLog's comparison, SVC_Status's
# conversion); a difference in a case with every time finite and in range
# fails the run.  The run is repeated with the IEEE copy built --coverage,
# where every executable line of the original must run.  Both runs are under
# a timeout.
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
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	CDEFS+=(-DVM_CALLBACKS)
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
fixture=sv_main_hw_h3.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DREF_PREFIX=c_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h3.c" -o "$OUT/$name/c_ref_h3.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DREF_PREFIX=f_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h3.c" -o "$OUT/$name/f_ref_h3.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h3_harness.c" -o "$OUT/$name/h3_harness.o"
	cc "$@" -o "$OUT/$name/h3_harness" "$OUT/$name/h3_harness.o" \
		"$OUT/$name/c_ref_h3.o" "$OUT/$name/f_ref_h3.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=q_snprintf
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h3_harness $CASES) || status=$?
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
	# SV_CheckLog: a swap past the high-water mark and after ten minutes,
	# none for an empty buffer or a recent swap, the sequence wrapping
	floor checklog 100000
	floor cl_swap_high 9000
	floor cl_swap_time 30000
	floor cl_noswap_empty 26000
	floor cl_noswap_recent 34000
	floor cl_wrap 3300
	# the replies: ping as a word and as A2A_PING, A2A_ACK, A2S_ECHO (of a
	# whole MAX_UDP_PACKET buffer too), status and its client rows
	floor ping_word 25000
	floor ping_char 18000
	floor ack 18000
	floor echo 29000
	floor echo_full 550
	floor status 24000
	floor status_rows 320000
	# log: a NACK for the sequence they have and for no fraglog file, the
	# log sent, cut at MAX_DATAGRAM+64, from a log_buf[0] with no NUL, and
	# with no sequence argument
	floor log_nack_seq 5400
	floor log_nack_nofile 6100
	floor log_sent 13000
	floor log_trunc 300
	floor log_spill 500
	floor log_noarg 7200
	floor connect 25000
	# rcon: the right password, a wrong one, one a character short or
	# long, none set, a command that fills
	# the 1024 bytes, more than 80 arguments, the packet printed with stale
	# bytes after it (to the end of the buffer in some)
	floor rcon_good 14000
	floor rcon_bad 7000
	floor rcon_near 1200
	floor rcon_nopw 5300
	floor rcon_fill 1200
	floor rcon_many 1200
	floor rcon_stale 12700
	floor rcon_stale_full 6300
	# everything else, and the packet shapes: an empty line, a second line,
	# a line past 2047 bytes, a header that is not -1, 0 to 4 bytes, a NUL,
	# quotes, comments, and the scripted argvs (a first token of one
	# character and a newline among them)
	floor bad 108000
	floor bad_empty 10000
	floor secondline 29000
	floor longline 5700
	floor badheader 21000
	floor short 8900
	floor nul 14500
	floor quoted 20000
	floor comment 20000
	floor scripted 15000
	floor script_nl 3700
fi
# -ffast-math may only move the comparisons and conversions of NaN, the
# infinities and differences past the int range.
grep -qE '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in [0-9]+ of [0-9]+ cases, 0 of them with every time finite and in range' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C in a case whose times are all finite and in range" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_h3.o >/dev/null 2>&1) || true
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
