#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H4a differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h4a.c (hexenworld/server/sv_main.c's client
#               drop and the frame helpers around it: SV_DropClient,
#               SV_CheckTimeouts, SV_GetConsoleCommands, SV_CheckVars and
#               the timeout, zombietime, password and spectator_password
#               cvars), -DH2W -DSERVERONLY as hwsv compiled it, against an
#               archive built with sv_main_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and the real
# common/qsnprint.c.  fclose is wrapped (-Wl,--wrap=fclose): the downloads
# SV_DropClient closes are fake FILE pointers the harness records.  The C
# original goes in twice, through c_ref_h4a.c, with SV_DropClient renamed:
# as plain IEEE C, which the Rust must match byte for byte, and with the
# engine's -O2 -ffast-math, whose differences from it are counted.  Those
# may come only from a NaN, an infinity or a time narrowed past FLT_MAX
# (SV_CheckTimeouts' comparisons); a difference in a case with every time
# finite and in range fails the run.  The run is repeated with the IEEE copy
# built --coverage, where every executable line of the original must run.
# Both runs are under a timeout.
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
fixture=sv_main_hw_h4a.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DREF_PREFIX=c_ -DSV_DropClient=c_SV_DropClient \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4a.c" -o "$OUT/$name/c_ref_h4a.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DREF_PREFIX=f_ -DSV_DropClient=f_SV_DropClient \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4a.c" -o "$OUT/$name/f_ref_h4a.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h4a_harness.c" -o "$OUT/$name/h4a_harness.o"
	cc "$@" -o "$OUT/$name/h4a_harness" "$OUT/$name/h4a_harness.o" \
		"$OUT/$name/c_ref_h4a.o" "$OUT/$name/f_ref_h4a.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=fclose
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h4a_harness $CASES) || status=$?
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
	# SV_DropClient: a spawned player, a spawned spectator with and without
	# SpectatorDisconnect, an unspawned client in siege with and without a
	# puzzle piece, any other unspawned state, a download closed, the
	# disconnect overflowing the channel, self truncated to int; the progs
	# changing what the C reads after them; sv.reliable_datagram overflowing
	# without allowoverflow (fatal)
	floor drop 100000
	floor drop_player 21000
	floor drop_spec_prog 4400
	floor drop_spec_noprog 4600
	floor drop_siege_piece 8500
	floor drop_siege_nopiece 16800
	floor drop_unspawned 44000
	floor drop_download 19000
	floor drop_msg_overflow 16700
	floor drop_trunc_self 2600
	floor prog_mutate 169000
	floor fatal 700
	# SV_CheckTimeouts, per client: dropped, kept, a zombie freed and kept,
	# NaN and infinite times, a time exactly at either limit
	floor timeouts 99000
	floor to_dropped 620000
	floor to_kept 1050000
	floor to_zombie_freed 176000
	floor to_zombie_kept 330000
	floor to_odd_time 360000
	floor to_edge 400000
	# SV_GetConsoleCommands: lines, empty ones among them
	floor console 99000
	floor console_lines 247000
	floor console_empty 35000
	# SV_CheckVars: nothing changed, needpass 0 to 3, "NONE", a needpass
	# that does not fit and one that fits with no byte to spare
	floor checkvars 99000
	floor cv_unchanged 30000
	floor cv_v0 6200
	floor cv_v1 14600
	floor cv_v2 14300
	floor cv_v3 33700
	floor cv_none_upper 13100
	floor cv_refused 6700
	floor cv_edge 500
fi
# -ffast-math may only move the comparisons of NaN, the infinities and
# times narrowed past FLT_MAX.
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
(cd "$OUT/cov" && gcov -o . c_ref_h4a.o >/dev/null 2>&1) || true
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
