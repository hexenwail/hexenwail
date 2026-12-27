#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
engine=$root/engine
tests=$engine/rust/sv_redirect_hw/tests
if [[ -n ${WORKDIR:-} ]]; then mkdir -p "$WORKDIR"; fi
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/sv-redirect-hw.XXXXXX")
trap 'rm -rf "$work"' EXIT
echo '== sv_redirect_hw: replay print routing, snapshots and wire records =='
cargo test --release --offline --manifest-path "$tests/../Cargo.toml" \
	--target-dir "$work/target" 2>&1 | tee "$work/replay.log"
for test in replay_c_fixtures every_full_packet_split_preserves_whole_prints; do
	grep -Fxq "test $test ... ok" "$work/replay.log" || {
		echo "FAIL: $test did not run and pass" >&2; exit 1
	}
done
records=$(grep -cvE '^(#|$)' "$tests/fixtures/sv_redirect_hw.txt")
(( records >= 385 )) || { echo "FAIL: only $records redirect records" >&2; exit 1; }
echo "== sv_redirect_hw: audit $records records against the C original =="
bash "$tests/gen_fixtures.sh" --check

echo '== sv_redirect_hw: real C variadic adapter + Rust sender -> C receiver =='
cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
	--target-dir "$work/target" --features sv_redirect_hw
bash "$tests/gen_fixtures.sh" --adapter "$work/target/release/libengine_rs.a"
