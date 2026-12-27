#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
# shellcheck source=engine/rust/sv_effect_hw/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_effect_hw}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export EFFECT_DRIVER=$OUT/effects EFFECT_SEEDS=${1:-14000}
OUT=$OUT bash "$here/gen_fixtures.sh" --check
if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then
	EFFECT_C_TICKS=$(<"$OUT/c.ticks")
	export EFFECT_C_TICKS
fi
compile_driver
link_driver "$engine/rust/sv_effect_hw_target.c" "$RUST_LIB"
replay -- --test-threads=1 --show-output | tee "$OUT/replay.log"
for test in effect_records save_load_state seed_recurrence effect_cpu_budget; do
	grep -Fxq "test $test ... ok" "$OUT/replay.log" || { echo "FAIL: missing $test" >&2; exit 1; }
done
echo 'RESULT: PASS'
