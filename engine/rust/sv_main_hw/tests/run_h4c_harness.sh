#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the sv_main_hw slice H4c differential harness (#469) and run it.
#
#   VARIANT=hw  sv_main_hw_h4c.c (hexenworld/server/sv_main.c's packet
#               reader and server frame, SV_ReadPackets and SV_Frame),
#               -DH2W -DSERVERONLY as hwsv compiled it, against an archive
#               built with sv_main_hw, as hwsv's is.
#
# RUST_LIB names the archive.  The binary also compiles the real
# engine/rust/sv_main_hw_target.c with hwsv's headers, and the real
# common/qsnprint.c.  rand and fclose are wrapped (-Wl,--wrap=rand,
# --wrap=fclose): SV_Frame's rand call is recorded on both sides, and
# SV_DropClient (reached through SV_CheckTimeouts) closes no real file.  The
# C original goes in twice, through c_ref_h4c.c, with SV_Frame renamed: as
# plain IEEE C, which the Rust must match byte for byte, and with the
# engine's -O2 -ffast-math, whose differences from it are counted in two
# kinds: those only in the doubles svs.stats sums (idle, active and their
# latched copies), where -ffast-math may reassociate SV_Frame's additions,
# and any other, which may come only from a NaN, an infinity or a huge time;
# one of the second kind in a case with every input finite fails the run.
# The run is repeated with the IEEE copy built --coverage, where every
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
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	CDEFS+=(-DVM_CALLBACKS)
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
fixture=sv_main_hw_h4c.c

# -Wno-comment: quakefs.h's "gfx/env/*_rt" inside a comment.
WARN=(-Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}

build() { # name ieee-cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" -DSV_Frame=c_SV_Frame \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4c.c" -o "$OUT/$name/c_ref_h4c.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -ffast-math -DSV_Frame=f_SV_Frame \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref_h4c.c" -o "$OUT/$name/f_ref_h4c.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/sv_main_hw_target.c" -o "$OUT/$name/sv_main_hw_target.o"
	cc "${INCS[@]}" "${WARN[@]}" -O2 -g \
		-c "$root/common/qsnprint.c" -o "$OUT/$name/qsnprint.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/h4c_harness.c" -o "$OUT/$name/h4c_harness.o"
	cc "$@" -o "$OUT/$name/h4c_harness" "$OUT/$name/h4c_harness.o" \
		"$OUT/$name/c_ref_h4c.o" "$OUT/$name/f_ref_h4c.o" \
		"$OUT/$name/sv_main_hw_target.o" "$OUT/$name/qsnprint.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -Wl,--wrap=fclose -Wl,--wrap=rand
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && timeout -k 10 "$LIMIT" ./h4c_harness $CASES) || status=$?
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
	# the frames, and the packets: banned, connectionless, short (read as
	# connectionless or as a channel packet by the stale bytes past them),
	# a 0-byte packet ending the reading early
	floor frames 425000
	floor packets 1560000
	floor banned 634000
	floor connless 250000
	floor short 133000
	floor short_connless 12600
	floor short_channel 66800
	floor early_end 31400
	# the client search: a client's address, a stranger's, a free slot
	# holding the sender's address before the client's, two clients on one
	# address (the first wins)
	floor from_client 458000
	floor stranger 220000
	floor free_same_adr 154000
	floor shared_adr 425000
	# the channel: accepted and refused, executed, a zombie's packet not
	# executed, the stubs changing what the C reads after them, packets at
	# INT_MAX
	floor nc_ok 343000
	floor nc_reject 114000
	floor exec 292000
	floor zombie_skip 51600
	floor nc_mutate 68800
	floor ex_mutate 58200
	floor packets_wrap 28600
	# the statistics: latched, count past STATFRAMES, count at INT_MAX; the
	# frame stubs changing what the C reads after them; odd times
	floor latch 102000
	floor count_past 28600
	floor count_wrap 13800
	floor stub_mutate 510000
	floor odd_frame 12400
	# the shared helpers each frame runs: a timeout, a fraglog swap, a
	# needpass update, terminal lines; the connectionless replies
	floor timeout_drop 1215000
	floor log_swap 41300
	floor needpass 47600
	floor console_lines 255000
	floor ping 68000
	floor echo 33700
	floor ack 34100
	floor bad 114000
	# slice I1's Master_Heartbeat, run for real: due, and sent to a master
	floor heartbeat 139000
	floor hb_sent 150000
fi
# -ffast-math may move the timing sums; anything else only with a NaN, an
# infinity or a huge time.
grep -qE '^engine flags: the C under -O2 -ffast-math differs from its IEEE reading in [0-9]+ of [0-9]+ cases: [0-9]+ only in the svs.stats timing sums \([0-9]+ of them with every input finite\), [0-9]+ elsewhere \(0 of them with every input finite\)' "$OUT/opt.log" || {
	echo "FAIL: the -ffast-math C differs from the IEEE C outside the timing sums in a case whose inputs are all finite" >&2
	exit 1
}

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== $VARIANT: the same run with C line coverage =="
build cov -O0 -g --coverage
status=0
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { grep -E '^(FAIL|MISMATCH)' "$OUT/cov.log" >&2 || tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . c_ref_h4c.o >/dev/null 2>&1) || true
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
