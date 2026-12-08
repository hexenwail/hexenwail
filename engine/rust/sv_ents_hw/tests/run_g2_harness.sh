#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_ents_hw slice G2 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_ents_hw_g2.c (hexenworld/server/sv_ents.c's packet entity
#               delta encoding: SV_ResolveAlphaField, SV_WriteDelta,
#               SV_EmitPacketEntities), -DH2W -DSERVERONLY as hwsv compiles
#               it, against an archive built with sv_ents_hw and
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
fixture=sv_ents_hw_g2.c

rename() { # prefix
	local s
	for s in sv_alpha_field_ofs SV_ResolveAlphaField SV_WriteDelta SV_EmitPacketEntities; do
		printf -- '-D%s=%s%s ' "$s" "$1" "$s"
	done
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
		-c "$here/c_ref_g2.c" -o "$OUT/$name/c_ref_g2.o"
	# shellcheck disable=SC2046
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math $(rename f_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_g2.c" -o "$OUT/$name/f_ref_g2.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_ents_hw_target.c" -o "$OUT/$name/sv_ents_hw_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/g2_harness.c" -o "$OUT/$name/g2_harness.o"
	cc "$@" -o "$OUT/$name/g2_harness" "$OUT/$name/g2_harness.o" \
		"$OUT/$name/c_ref_g2.o" "$OUT/$name/f_ref_g2.o" \
		"$OUT/$name/world_target.o" "$OUT/$name/sv_ents_hw_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./g2_harness $CASES) || status=$?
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
	floor resolve 100000
	floor found 50000
	floor none 40000
	floor null_def 10000
	floor emit 100000
	floor nodelta 30000
	floor delta 60000
	floor update 20000
	floor new 30000
	floor remove 100000
	floor same_frame 1000
	for o in origin angle colormap skin drawflags frame effects model8 model16 \
		scale abslight alpha morebits2; do
		floor "$o" 100000
	done
	floor sound 50000
	floor alpha_gated 30000
	floor class_dep 50000
	floor class_oor 20000
	floor unset 5000
	floor ge512 3000
	floor u_remove 500
	floor bad_edict 3000
	floor not_precached 3000
	floor sz_fatal 10000
	floor overflowed 3000
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_g2.o >/dev/null 2>&1) || true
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
