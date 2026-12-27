#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Build the two C variants, with the same Rust message/sizebuf dependencies
# but no Rust effects or target adapter, and audit the complete text fixture.
set -euo pipefail
# shellcheck source=engine/rust/sv_effect_hw/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"
case ${1:-} in ''|--check) ;; *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;; esac
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT" "$here/fixtures"
OUT=$(cd "$OUT" && pwd)
file=$here/fixtures/effects.txt
cargo build --offline --release --manifest-path "$engine/rust/Cargo.toml" \
	--target-dir "$OUT/support" --no-default-features --features msg_io,sizebuf
rename() { # prefix
	for symbol in SV_SendEffect SV_ParseEffect SV_ParseMultiEffect SV_GetMultiEffectId \
		      SV_setseed SV_seedrand SV_SaveEffects SV_LoadEffects; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)
cc "${flags[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$OUT/fastmath.o"
build() { # dir oracle-cflags...
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "$@" "${c_names[@]}" -c "$here/original.c" -o "$dir/original.o"
	# Only original.c is instrumented, never the scenario or the delivery code.
	cc "${flags[@]}" "${ieee[@]}" -DGENERATE -O2 "$here/gen_fixtures.c" "$dir/original.o" \
		"$OUT/fastmath.o" "$OUT/support/release/libengine_rs.a" "$gc" "$@" -lm -o "$dir/generate"
}
build opt -O2
timeout -k 10 "$EFFECT_TIMEOUT" "$OUT/opt/generate" >"$OUT/effects.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$file" "$OUT/effects.txt"
fi
if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then
	timeout -k 10 "$EFFECT_TIMEOUT" "$OUT/opt/generate" --bench >"$OUT/c.ticks"
fi
if [[ -z ${HARNESS_SKIP_COVERAGE:-} ]]; then
	build cov -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
	rm -f "$OUT/cov/original.gcda" "$OUT/cov/original.c.gcov"
	(cd "$OUT/cov" && HARNESS_FASTMATH=0 timeout -k 10 "$EFFECT_TIMEOUT" ./generate >effects.txt &&
		gcov -o . original.o >/dev/null)
	diff -u "$OUT/effects.txt" "$OUT/cov/effects.txt"
	gcov_file=$OUT/cov/original.c.gcov
	[[ -s $gcov_file ]] || { echo 'FAIL: gcov produced no original.c.gcov' >&2; exit 1; }
	if grep -E '^ *(#####|=====):' "$gcov_file"; then
		echo 'FAIL: unexecuted original.c lines' >&2; exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file")
	echo "coverage: every executable line of original.c ran ($lines), no exemptions"
fi
if [[ ${1:-} != --check ]]; then
	cp "$OUT/effects.txt" "$file"
fi
