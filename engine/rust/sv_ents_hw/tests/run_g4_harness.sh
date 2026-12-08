#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_ents_hw slice G4 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_ents_hw_g4.c (the last of hexenworld/server/sv_ents.c:
#               SV_WriteEntitiesToClient and SV_WritePlayersToClient),
#               -DH2W -DSERVERONLY as hwsv compiled it, against an archive
#               built with sv_ents_hw and world_trace_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/world_target.c and engine/rust/sv_ents_hw_target.c with hwsv's
# headers.  The C original goes in twice: as plain IEEE C, which the Rust
# must match byte for byte, and with the engine's -O2 -ffast-math, whose
# differences are only counted (see sv_ents_hw.rs).  The run is repeated with
# the IEEE copy built --coverage, where every executable line of the original
# must run (the MGNET arm is not compiled, so it has none).  Both runs are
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
RUST_LIB="${RUST_LIB:?set RUST_LIB to the archive built with sv_ents_hw,world_trace_hw}"
OUT="${OUT:-$(mktemp -d)}"
CASES="${HARNESS_CASES:-}"
mkdir -p "$OUT"
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = hw ] || { echo "error: VARIANT must be hw (this slice is HexenWorld's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
      -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DH2W -DSERVERONLY)
fixture=sv_ents_hw_g4.c

rename() { # prefix
	printf -- '-DSV_WriteEntitiesToClient=%sSV_WriteEntitiesToClient ' "$1"
	printf -- '-DSV_WritePlayersToClient=%sSV_WritePlayersToClient ' "$1"
	printf -- '-Dcardioid_rating=%scardioid_rating ' "$1"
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
		-c "$here/c_ref_g4.c" -o "$OUT/$name/c_ref_g4.o"
	# shellcheck disable=SC2046
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math $(rename f_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_g4.c" -o "$OUT/$name/f_ref_g4.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_ents_hw_target.c" -o "$OUT/$name/sv_ents_hw_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/g4_harness.c" -o "$OUT/$name/g4_harness.o"
	cc "$@" -o "$OUT/$name/g4_harness" "$OUT/$name/g4_harness.o" \
		"$OUT/$name/c_ref_g4.o" "$OUT/$name/f_ref_g4.o" \
		"$OUT/$name/world_target.o" "$OUT/$name/sv_ents_hw_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./g4_harness $CASES) || status=$?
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
	floor message 30000
	floor sz_fatal 4000
	floor overflowed 2500
	# EDICT_NUM (MAX_CLIENTS+1) runs before the loop test, so a server of
	# 33 edicts or fewer still reaches it
	floor edict33_fatal 1000
	floor loop_empty 2000
	# the players
	floor playerinfo 400000
	floor player_sound 150000
	floor self 60000
	floor spectator_rec 15000
	floor spec_track 3000
	floor dwarf_sees 25000
	floor not_visible 100000
	floor msec_clamp 150000
	floor msec_neg 60000
	floor corpse 200000
	floor pm_match 250000
	# sv_playermodel[5]: 0 as the engine leaves it, and drawn
	floor pm_zero 80000
	floor pm5 7000
	floor siege_skin 40000
	# playermodel set by an earlier client and never cleared
	floor sticky 12000
	# effects past the 32-bit range through the 64-bit long
	floor effects_long 40000
	for o in pf_msec pf_command pf_velocity1 pf_velocity2 pf_velocity3 pf_model \
		pf_skinnum pf_effects pf_weaponframe pf_dead pf_crouch pf_effects2 \
		pf_drawflags pf_scale pf_abslight pf_sound; do
		floor "$o" 25000
	done
	# the entities
	floor delta 20000
	floor full 8000
	floor alias 3000
	floor pack_full 1000
	floor packed 100000
	floor entity 700000
	floor no_model 300000
	floor empty_model 130000
	floor nodraw_ent 500000
	floor hidden_ent 250000
	floor neg_leafs 50000
	floor alpha_field 15000
	floor alpha_set 8000
	floor alpha_past 7000
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_g4.o >/dev/null 2>&1) || true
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
