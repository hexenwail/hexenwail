#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
part=${1:?expected h1, h2 or h3}
[[ ${VARIANT:-hw} == hw ]] || exit 2
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
export OUT
if [[ $part == h3 && ${VM_CALLBACKS:-0} == 1 ]]; then
	VM_HOST_CHECK=$(bash "$here/../../../../../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
OUT=$OUT/audit bash "$here/gen_fixtures.sh" --check "$part"
bash "$here/build.sh" "$part" replay
PACKET_TIMEOUT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}
export PACKET_PART=$part PACKET_DRIVER="$OUT/replay/driver" PACKET_TIMEOUT
cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/cargo" \
	--test packets -- --show-output --test-threads=1 | tee "$OUT/replay.log"
grep -q '^test properties \.\.\. ok$' "$OUT/replay.log"
grep -q '^test replay \.\.\. ok$' "$OUT/replay.log"
grep -q '^sv_main_hw replay: PASS (200000 cases)$' "$OUT/replay.log"
echo 'RESULT: PASS'
