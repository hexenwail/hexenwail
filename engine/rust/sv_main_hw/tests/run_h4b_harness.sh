#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H4b differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h4b.c (hexenworld/server/sv_main.c's connection
#               request, SVC_DirectConnect), -DH2W -DSERVERONLY as hwsv
#               compiled it, against an archive built with sv_main_hw, as
#               hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and the real
# common/qsnprint.c.  fclose is wrapped (-Wl,--wrap=fclose): the downloads
# a reconnect's SV_DropClient closes are fake FILE pointers the harness
# records.  The C original goes in twice, through c_ref_h4b.c, with
# SVC_DirectConnect renamed: as plain IEEE C, which the Rust must match byte
# for byte, and with the engine's -O2 -ffast-math.  SVC_DirectConnect does
# no float arithmetic (it converts ints to float for Cvar_SetValueQuick and
# copies the spawn parms), so the two C builds must not differ at all: any
# difference fails the run.  The run is repeated with the IEEE copy built
# --coverage, where every executable line of the original must run.  Both
# runs are under a timeout.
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
fixture=sv_main_hw_h4b.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DSVC_DirectConnect=c_SVC_DirectConnect \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4b.c" -o "$OUT/$name/c_ref_h4b.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DSVC_DirectConnect=f_SVC_DirectConnect \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4b.c" -o "$OUT/$name/f_ref_h4b.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h4b_harness.c" -o "$OUT/$name/h4b_harness.o"
	cc "$@" -o "$OUT/$name/h4b_harness" "$OUT/$name/h4b_harness.o" \
		"$OUT/$name/c_ref_h4b.o" "$OUT/$name/f_ref_h4b.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=fclose
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h4b_harness $CASES) || status=$?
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
	# the password tests: each refusal, each pass, a spectator value of
	# "0", a password "NONE" or "None" taken for none, a matching password,
	# one that matches only in another case
	floor calls 420000
	floor spec_pw_fail 71000
	floor pw_fail 181000
	floor spec_pass 50000
	floor player_pass 121000
	floor spec_zero 34000
	floor pw_none_anycase 65000
	floor pw_match 8300
	floor pw_case 6500
	# a reconnect, with the progs run in the drop, and an address with the
	# same ip on another port, which is not one
	floor reconnect 132000
	floor reconnect_prog 46000
	floor cmpadr_same_ip 44000
	# the three clamps, the third's value not 32 - maxclients, and limits at
	# the int range's ends
	floor clamp_mc 8900
	floor clamp_ms 17000
	floor clamp_sum 51000
	floor clamp_bug 32000
	floor int_overflow 8500
	# refusals for a full server, and no free slot after all
	floor full_player 55000
	floor full_spec 13600
	floor miscounted 11700
	# accepted, as a spectator and a player, with each protocol
	floor accept 90000
	floor accept_spec 34000
	floor accept_player 56000
	floor proto_set 30000
	floor proto_A 13000
	floor proto_c 6400
	floor proto_plain 41000
	# the userinfo copy: filtered with sv_highchars off, filling the copy
	# either way, a token past 1023 bytes, the *spectator key refused
	floor hc_off 68000
	floor hc_filtered 47000
	floor hc_off_full 22000
	floor hc_on_trunc 33000
	floor arg_trunc 51000
	floor star_refused 34000
	# the progs: NaN parms, a change after the call the C reads after it, a
	# fatal overflow in the drop, a name another client has
	floor parm_nan 90000
	floor prog_mutate 69000
	floor fatal 260
	floor dup_name 10700
fi
# SVC_DirectConnect does no float arithmetic: the -ffast-math C may not
# differ from the IEEE C in any case.
grep -qE '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in 0 of [0-9]+ cases' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_h4b.o >/dev/null 2>&1) || true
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
