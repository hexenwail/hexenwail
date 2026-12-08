#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H2 differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h2.c (hexenworld/server/sv_main.c's packet
#               filtering: StringToFilter, the addip, removeip, listip and
#               writeip commands, SV_SendBan, SV_FilterPacket, the filter
#               list and the filterban cvar), -DH2W -DSERVERONLY as hwsv
#               compiled it, against an archive built with sv_main_hw, as
#               hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and wraps fclose
# (-Wl,--wrap=fclose) so writeip's file is read back when the C or the Rust
# closes it.  The C original goes in twice, through c_ref_h2.c: as plain
# IEEE C, which the Rust must match byte for byte, and with the engine's -O2
# -ffast-math, which must not differ from it (there is no float arithmetic
# in this slice; the earlier slices count such differences).  The
# run is repeated with the IEEE copy built --coverage, where every
# executable line of the original must run.  Both runs are under a timeout.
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
fixture=sv_main_hw_h2.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DREF_PREFIX=c_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h2.c" -o "$OUT/$name/c_ref_h2.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DREF_PREFIX=f_ \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h2.c" -o "$OUT/$name/f_ref_h2.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h2_harness.c" -o "$OUT/$name/h2_harness.o"
	cc "$@" -o "$OUT/$name/h2_harness" "$OUT/$name/h2_harness.o" \
		"$OUT/$name/c_ref_h2.o" "$OUT/$name/f_ref_h2.o" \
		"$OUT/$name/sv_main_hw_target.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=fclose
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h2_harness $CASES) || status=$?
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
	# addip: a free slot taken, an append, the full list, a refused address
	# (into a slot holding an old mask), 255.255.255.255
	floor add 230000
	floor add_reuse 125000
	floor add_append 100000
	floor add_full 550
	floor add_bad 27000
	floor add_stale_mask 19000
	floor add_all255 10000
	# removeip: found (and the rest moved down), not found, refused
	floor remove_found 60000
	floor remove_shift 54000
	floor remove_missing 82000
	floor remove_bad 11000
	# listip and writeip, short lists and near 1024, Sys_fopen failing
	floor list 70000
	floor list_big 2300
	floor write 70000
	floor write_big 2000
	floor write_fail 10000
	# SV_FilterPacket: a match and none, filterban 0 and neither 0 nor 1, a
	# free slot matched; SV_SendBan
	floor filter_match 82000
	floor filter_nomatch 61000
	floor filter_ban0 43000
	floor filter_ban_odd 28000
	floor filter_free_hit 4400
	floor sendban 72000
	# StringToFilter, in addresses it read: other separators, groups past
	# the fourth or junk after it, 256 and up, past the int range, of 100 to
	# 127 digits and of exactly 127, leading zeros, a 0 group, read back
	# from a filter; refused empty, at the start, after a separator; and
	# the Rust's groups of 128 digits or more
	floor sep_other 84000
	floor trailing 17000
	floor wrap 59000
	floor huge 41000
	floor group100 21000
	floor group127 11000
	floor lead0 64000
	floor zero 76000
	floor from_entry 82000
	floor bad_empty 1500
	floor bad_start 13000
	floor bad_after 23000
	floor long_rust 1000
fi
# The -ffast-math build has nothing to change: this slice has no float
# arithmetic, so a difference would be a finding, not a count.
grep -q '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in 0 of ' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C in this slice, which has no float arithmetic" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_h2.o >/dev/null 2>&1) || true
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
