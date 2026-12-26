#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Build the sv_ccmds_hw differential harness (#1171) and run it.
#
# RUST_LIB names the archive built with --features sv_ccmds_hw.  original.c
# goes in twice: as plain IEEE C (c_), which the Rust must match byte for
# byte, and with the engine's -O2 -ffast-math (f_), whose differences are
# only counted and must all come from fixtures that drew a NaN (see
# sv_ccmds_hw.rs).  The run is then repeated with the IEEE copy built
# --coverage, where every executable line of original.c must run.
#
# An optional first argument sets the seed count (default 6000);
# HARNESS_SKIP_COVERAGE=1 skips the coverage pass (ccmds_mutants.sh).
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_ccmds_hw}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	flags+=(-DVM_CALLBACKS -I"$engine/rust")
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
ieee=(-fno-fast-math -ffp-contract=off)
# Every function, static ones included, so a symbol never collides with
# the Rust's and gcov reports each by its C name.
rename() { # prefix
	for symbol in SV_SetMaster_f SV_Quit_f SV_Logfile_f SV_Fraglogfile_f SV_SetPlayer SV_God_f \
		      SV_Noclip_f SV_Give_f SV_Map_f SV_Kick_f SV_Smite_f SV_Status_f SV_ConSay_f \
		      SV_Heartbeat_f SV_Serverinfo_f SV_Localinfo_f SV_User_f SV_Gamedir SV_Gamedir_f \
		      SV_Floodprot_f SV_Floodprotmsg_f SV_Restart_f SV_InitOperatorCommands; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 900 || echo 600)}

build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "$@" "${c_names[@]}" -c "$here/original.c" -o "$dir/original.o"
	# The engine's own flags for this C (engine/CMakeLists.txt).
	cc "${flags[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$dir/fastmath.o"
	cc "${flags[@]}" "${ieee[@]}" -O2 "$here/diff_harness.c" "$engine/rust/sv_ccmds_hw_target.c" \
		"$engine/../common/strlcpy.c" "$engine/../common/strlcat.c" "$engine/../common/qsnprint.c" \
		"$dir/original.o" "$dir/fastmath.o" "$RUST_LIB" "$@" "$gc" -lm -ldl -o "$dir/sv_ccmds_hw_diff"
}

run() { # dir args...
	local dir=$1 status=0; shift
	(cd "$dir" && timeout -k 10 "$LIMIT" ./sv_ccmds_hw_diff "$@") || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

echo "== sv_ccmds_hw: $VARIANT =="
build opt -O2
run "$OUT/opt" "$@"

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== sv_ccmds_hw: the same cases with C line coverage =="
build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
status=0
HARNESS_FASTMATH=0 HARNESS_SKIP_BENCH=1 run "$OUT/cov" "$@" >"$OUT/cov.log" 2>&1 || status=$?
[ "$status" -eq 0 ] || { tail -20 "$OUT/cov.log" >&2; exit 1; }
(cd "$OUT/cov" && gcov -o . original.o >/dev/null 2>&1) || true
gcov_file=$OUT/cov/original.c.gcov
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no original.c.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of original.c the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of original.c ran ($lines), no exemptions"
echo "RESULT: PASS"
