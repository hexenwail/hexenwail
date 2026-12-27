#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Audit IEEE observations, fast-math differences and C line coverage.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
[[ ${VARIANT:-hwsv} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
if [[ -z ${OUT:-} ]]; then trap 'rm -rf "$OUT"' EXIT; fi
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
# The original driver used the Rust message and buffer routines on both
# sides. Build just those features here, never sv_ucmd_hw or RUST_LIB.
cargo build --manifest-path "$engine/rust/Cargo.toml" --release --offline \
	--target-dir "$OUT/io" --features msg_io,sizebuf
# shellcheck source-path=SCRIPTDIR
# shellcheck source=native.sh
source "$here/native.sh"
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 900 || echo 600)}
ieee=(-fno-fast-math -ffp-contract=off)
# Every function, static ones included, so __thisfunc__ (__func__ + 2)
# names each as the engine did.
rename() { # prefix
	for symbol in SV_New_f SV_SoundlistChunks SV_Soundlist_f SV_ModellistChunks SV_Modellist_f \
		      SV_PreSpawn_f SV_Spawn_f SV_SpawnSpectator SV_Begin_f SV_NextDownload_f \
		      SV_BeginDownload_f SV_Say SV_Say_f SV_Say_Team_f SV_Pings_f SV_Kill_f SV_Drop_f \
		      SV_PTrack_f SV_Rate_f SV_Msg_f SV_SetInfo_f SV_ShowServerinfo_f \
		      SV_ExecuteUserCommand SV_ExecuteClientMessage SV_UserInit; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)

build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	rm -f "$dir/original.gcda" "$dir/original.c.gcov"
	"$CC" "${flags[@]}" "${ieee[@]}" "$@" "${c_names[@]}" -c "$here/original.c" -o "$dir/original.o"
	# The engine's own flags for this C (engine/CMakeLists.txt).
	"$CC" "${flags[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$dir/fastmath.o"
	"$CC" "${flags[@]}" "${ieee[@]}" -O2 "$here/gen_fixtures.c" "${common[@]}" \
		"$dir/original.o" "$dir/fastmath.o" "$OUT/io/release/libengine_rs.a" "$@" "$gc" -lm -o "$dir/generate"
}

run() { # dir args...
	local dir=$1 status=0; shift
	(cd "$dir" && timeout -k 10 "$LIMIT" ./generate "$@") || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

fixture=$here/fixtures/hwsv.txt
build opt -O2
run "$OUT/opt" >"$OUT/hwsv.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$fixture" "$OUT/hwsv.txt"
else
	cp "$OUT/hwsv.txt" "$fixture"
fi
if [[ -n ${CPU_FILE:-} && -z ${HARNESS_SKIP_BENCH:-} ]]; then
	run "$OUT/opt" --bench >"$CPU_FILE"
fi

[ -n "${HARNESS_SKIP_COVERAGE:-}" ] && { echo "RESULT: PASS (coverage skipped)"; exit 0; }

echo "== sv_ucmd_hw: the same cases with C line coverage =="
build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
status=0
HARNESS_FASTMATH=0 run "$OUT/cov" >"$OUT/cov.txt" 2>"$OUT/cov.log" || status=$?
[ "$status" -eq 0 ] || { tail -20 "$OUT/cov.log" >&2; exit 1; }
diff -u "$OUT/hwsv.txt" "$OUT/cov.txt"
(cd "$OUT/cov" && gcov -o . original.o >/dev/null)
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
