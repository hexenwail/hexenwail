#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H1 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h1.c (hexenworld/server/sv_main.c's SV_CalcPing,
#               SV_FullClientUpdate and SV_ExtractFromUserinfo), -DH2W
#               -DSERVERONLY as hwsv compiled it, against an archive built
#               with sv_main_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and common/qsnprint.c
# (q_snprintf, which the C and the port call; the link wraps it to log each
# call).  The C original goes in twice: as plain IEEE C, which the Rust must
# match byte for byte, and with the engine's -O2 -ffast-math, whose
# differences are only counted (see sv_main_hw.rs).  The run is repeated with
# the IEEE copy built --coverage, where every executable line of the original
# must run.  Both runs are under a timeout.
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
fixture=sv_main_hw_h1.c

rename() { # prefix
	printf -- '-DSV_CalcPing=%sSV_CalcPing ' "$1"
	printf -- '-DSV_FullClientUpdate=%sSV_FullClientUpdate ' "$1"
	printf -- '-DSV_ExtractFromUserinfo=%sSV_ExtractFromUserinfo ' "$1"
}
# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	# shellcheck disable=SC2046  # rename's words are meant to split
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" $(rename c_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h1.c" -o "$OUT/$name/c_ref_h1.o"
	# shellcheck disable=SC2046
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math $(rename f_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h1.c" -o "$OUT/$name/f_ref_h1.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h1_harness.c" -o "$OUT/$name/h1_harness.o"
	cc "$@" -o "$OUT/$name/h1_harness" "$OUT/$name/h1_harness.o" \
		"$OUT/$name/c_ref_h1.o" "$OUT/$name/f_ref_h1.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=q_snprintf
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h1_harness $CASES) || status=$?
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
never() { # outcome: what #679 made impossible, at any case count
	local n
	n=$(sed -n 's/^outcomes:.* '"$1"'=\([0-9]*\).*/\1/p' "$OUT/opt.log")
	[ "$n" = 0 ] || {
		echo "FAIL: outcome $1 is ${n:-missing}, must be 0 (#679)" >&2
		exit 1
	}
}
# A rename copied from past the name's end, a call that never ended, and a
# name the info string refused for its `"'.
never stale
never endless
never quote_refused
if [ -z "$CASES" ]; then
	# the name: missing, empty, trimmed, too long to store, renamed
	floor name_missing 3100
	floor name_empty 6600
	floor lead 17000
	floor trail 17000
	floor all_spaces 5100
	floor renamed 33000
	floor long80 4900
	floor refused64 5700
	floor console 3400
	floor unnamed 650
	# the duplicate loop: one rename and a chain, the "(n)" and "(nn)"
	# strips, and a rename the userinfo could not store, which the loop goes
	# on past (before #679 it never ended); names with a `"' to drop
	floor dup 67000
	floor dup_chain 44000
	floor strip3 46000
	floor strip4 3600
	floor refused_rename 2100
	floor length_exceeded 3800
	floor quote 22000
	floor quote_dup 8000
	floor highchars_off 16000
	# the client's name compared with the userinfo's, and among them names
	# with a byte of 128 or more (read signed, they were dropped)
	floor name_checked 62000
	floor high_name 570
	# rate, playerclass and msg, each clamp
	floor rate 45000
	floor rate_low 21000
	floor rate_high 5900
	floor rate_empty 3900
	floor class 55000
	floor class_paladin 12000
	floor class_siege_high 2300
	floor class_range0 7100
	floor class_demon0 3600
	floor class_rewrite 25000
	floor class_dead 29000
	floor msg 39000
	# SV_FullClientUpdate and SV_CalcPing
	floor update 73000
	floor siege 22000
	floor siege_noprogs 15000
	floor sz_fatal 6900
	floor overflowed 3200
	floor prefixed 47000
	floor self 17000
	floor ping_none 16000
	floor ping_mean 56000
	floor ping_intmin 15000
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_h1.o >/dev/null 2>&1) || true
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
