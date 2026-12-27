#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
# shellcheck source=engine/rust/sv_send_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_send_hw}"
bash "$here/gen_fixtures.sh" --check
rust_replay "$@"
if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then
	# Keep compilation and the oracle audit out of the measured sections.
	# Interleave independent binaries; compare process CPU, never wall time.
	c1=$(timeout -k 10 "$LIMIT" "$OUT/oracle" bench)
	r1=$(timeout -k 10 "$LIMIT" "$OUT/send" bench)
	r2=$(timeout -k 10 "$LIMIT" "$OUT/send" bench)
	c2=$(timeout -k 10 "$LIMIT" "$OUT/oracle" bench)
	awk -v c1="$c1" -v c2="$c2" -v r1="$r1" -v r2="$r2" 'BEGIN {
		c = c1+c2; r = r1+r2;
		if (c <= 0 || r <= 0) exit 1;
		printf "CPU C %.3fs Rust %.3fs (%.3fx)\n", c, r, r/c;
		if (r > 2*c) exit 1;
	}'
fi
echo 'RESULT: PASS'
