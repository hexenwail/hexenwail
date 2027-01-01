#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
# shellcheck source=engine/rust/sv_spawn_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_spawn_hw,server_layout}"
bash "$here/gen_fixtures.sh" --check
rust_replay "$@"
if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then
	# Keep compilation and the oracle audit out of the measured sections.
	# Interleave independent binaries; compare process CPU, never wall time.
	c1=$(timeout -k 10 "$LIMIT" "$OUT/oracle" bench)
	r1=$(timeout -k 10 "$LIMIT" "$OUT/spawn" bench)
	f1=$(timeout -k 10 "$LIMIT" "$OUT/oracle" fast)
	r2=$(timeout -k 10 "$LIMIT" "$OUT/spawn" bench)
	c2=$(timeout -k 10 "$LIMIT" "$OUT/oracle" bench)
	f2=$(timeout -k 10 "$LIMIT" "$OUT/oracle" fast)
	awk -v c1="$c1" -v c2="$c2" -v r1="$r1" -v r2="$r2" -v f1="$f1" -v f2="$f2" 'BEGIN {
		c = c1+c2; r = r1+r2; f = f1+f2;
		if (c <= 0 || r <= 0 || f <= 0) exit 1;
		printf "CPU C %.3fs Rust %.3fs (%.3fx), fast-math C %.3fs (Rust %.3fx of it)\n", c, r, r/c, f, r/f;
		if (r > 2*c) exit 1;
	}'
fi
echo 'RESULT: PASS'
