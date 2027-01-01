#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_ucmd_hw,server_layout}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
if [[ -z ${OUT:-} ]]; then trap 'rm -rf "$OUT"' EXIT; fi
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
RUST_LIB=$(realpath "$RUST_LIB")
export OUT RUST_LIB VM_CALLBACKS=${VM_CALLBACKS:-0} UCMD_SEEDS=${1:-6000}
export CARGO_TARGET_DIR=$OUT/target
unset CPU_FILE
if [[ ${REPLAY_MUTANT:-0} != 1 ]]; then
	if [[ -z ${HARNESS_SKIP_BENCH:-} ]]; then export CPU_FILE=$OUT/bench; fi
	bash "$here/gen_fixtures.sh" --check
fi
args=(--release --offline --manifest-path "$here/../Cargo.toml" --test replay)
cargo test "${args[@]}" --no-run || exit 2
if ! cargo test "${args[@]}" -- --show-output --test-threads=1 2>"$OUT/replay.err" | tee "$OUT/replay.log"; then
	cat "$OUT/replay.err" >&2
	if [[ -n ${HARNESS_MISMATCH_EXIT:-} ]] && grep -Eq 'ucmd fixture mismatch at seed|#1161 prespawn index / download policy' "$OUT/replay.log" "$OUT/replay.err"; then
		exit 42
	fi
	exit 1
fi
cat "$OUT/replay.err" >&2
for test in commands_and_messages rate_and_payload; do
	grep -F "test $test ... ok" "$OUT/replay.log" >/dev/null
done
echo 'RESULT: PASS'
