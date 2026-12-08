#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_ents_hw slice G3 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_ents_hw_g3.c (hexenworld/server/sv_ents.c's inventory
#               update, SV_WriteInventory), -DH2W -DSERVERONLY as hwsv
#               compiles it, against an archive built with sv_ents_hw and
#               world_trace_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/world_target.c and engine/rust/sv_ents_hw_target.c with hwsv's
# headers.  The C original goes in twice: as plain IEEE C, which the Rust
# must match byte for byte, and with the engine's -O2 -ffast-math, whose
# differences are only counted (see sv_ents_hw.rs).  The run is repeated with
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
RUST_LIB="${RUST_LIB:?set RUST_LIB to the archive built with sv_ents_hw,world_trace_hw}"
OUT="${OUT:-$(mktemp -d)}"
CASES="${HARNESS_CASES:-}"
mkdir -p "$OUT"
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = hw ] || { echo "error: VARIANT must be hw (this slice is HexenWorld's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
      -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DH2W -DSERVERONLY)
fixture=sv_ents_hw_g3.c

rename() { # prefix
	printf -- '-DSV_WriteInventory=%sSV_WriteInventory ' "$1"
}
# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 300 || echo 900)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	# shellcheck disable=SC2046  # rename's words are meant to split
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" $(rename c_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_g3.c" -o "$OUT/$name/c_ref_g3.o"
	# shellcheck disable=SC2046
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math $(rename f_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_g3.c" -o "$OUT/$name/f_ref_g3.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_ents_hw_target.c" -o "$OUT/$name/sv_ents_hw_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/g3_harness.c" -o "$OUT/$name/g3_harness.o"
	cc "$@" -o "$OUT/$name/g3_harness" "$OUT/$name/g3_harness.o" \
		"$OUT/$name/c_ref_g3.o" "$OUT/$name/f_ref_g3.o" \
		"$OUT/$name/world_target.o" "$OUT/$name/sv_ents_hw_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./g3_harness $CASES) || status=$?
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
	floor send_all 15000
	floor send_all_odd 8000
	floor quiet_end 10000
	floor message 60000
	floor sz_fatal 8000
	floor overflowed 3000
	for o in test1 test2 test4 test8 test16 test32 test64; do
		floor "$o" 50000
	done
	# only send_all_v sets a bit of sc2's top byte
	floor test128 10000
	floor int_min 100000
	floor byte_wrap 500000
	floor empty_string 20000
	# which of sc1 and sc2 the message carried
	floor sc1_only 10000
	floor sc2_only 3000
	floor sc_both 50000
	# each field SV_WriteInventory diffs, by its bit in the C's message
	for o in health level intelligence wisdom strength dexterity teleport_time \
		bluemana greenmana experience cnt_torch cnt_h_boost cnt_sh_boost \
		cnt_mana_boost cnt_teleport cnt_tome cnt_summon cnt_invisibility \
		cnt_glyph cnt_haste cnt_blast cnt_polymorph cnt_flight \
		cnt_cubeofforce cnt_invincibility artifact_active artifact_low \
		movetype cameramode hasted inventory rings_active rings_low \
		armor_amulet armor_bracer armor_breastplate armor_helmet ring_flight \
		ring_water ring_turning ring_regeneration puzzle_inv1 puzzle_inv2 \
		puzzle_inv3 puzzle_inv4 puzzle_inv5 puzzle_inv6 puzzle_inv7 \
		puzzle_inv8 max_health max_mana flags; do
		floor "$o" 30000
	done
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_g3.o >/dev/null 2>&1) || true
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
