#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Reproduce the frozen IEEE records. Link only the shared message/buffer
# dependencies, not the Rust port under audit.
set -euo pipefail
# shellcheck source=engine/rust/sv_send_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"
case ${1:-} in ''|--check) ;; *) echo 'expected --check or no argument' >&2; exit 2;; esac
cargo build --offline --release --manifest-path "$engine/rust/Cargo.toml" \
	--target-dir "$OUT/deps" --features msg_io,sizebuf

rename() { # prefix
	for symbol in SV_FindModelNumbers SV_WriteClientdataToMessage SV_SendClientMessages SV_SendMessagesToAll; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t c_names < <(rename c_)
mapfile -t f_names < <(rename f_)
build() {
	local dir=$1 bin=$2; shift 2
	mkdir -p "$dir"
	cc "${flags[@]}" "${ieee[@]}" "$@" "${c_names[@]}" -c "$here/original.c" -o "$dir/original.o"
	cc "${flags[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$dir/fastmath.o"
	cc "${flags[@]}" "${ieee[@]}" -DGENERATE "$here/gen_fixtures.c" "${extra[@]}" \
		"$dir/original.o" "$dir/fastmath.o" "$OUT/deps/release/libengine_rs.a" "$@" -O2 "$gc" -lm -o "$bin"
}

build "$OUT/opt" "$OUT/oracle" -O2
timeout -k 10 "$LIMIT" "$OUT/oracle" >"$OUT/send.txt"
if [[ ${1:-} == --check ]]; then
	diff -u "$fixture" "$OUT/send.txt"
else
	mkdir -p "$here/fixtures"
	cp "$OUT/send.txt" "$fixture"
fi
if [[ -n ${HARNESS_SKIP_COVERAGE:-} ]]; then exit 0; fi
# Never inherit coverage counters from an earlier invocation in the same OUT.
rm -f "$OUT/cov/original.gcda" "$OUT/cov/original.c.gcov"
build "$OUT/cov" "$OUT/cov/audit" -O0 -g --coverage -Wno-cpp -DHARNESS_GCOV
HARNESS_FASTMATH=0 timeout -k 10 "$LIMIT" "$OUT/cov/audit" >"$OUT/cov.txt"
diff -u "$OUT/send.txt" "$OUT/cov.txt"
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
((lines > 0)) || { echo 'gcov reported no executed lines' >&2; exit 1; }
echo "coverage: every executable line of original.c ran ($lines), no exemptions"
