#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The mutation control runs just this half, never a moving oracle.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../../.." && pwd)
export PORT=$1
: "${VARIANT:?set VARIANT=h2 or hw}" "${OUT:?set OUT to the work directory}"
mkdir -p "$OUT"
if [[ $PORT == move && $VM_CALLBACKS == 1 ]]; then
	host=both
	if [[ $VARIANT == hw ]]; then host=hwsv; fi
	VM_HOST_CHECK=$(bash "$root/scripts/build-vm-disposition.sh" "$OUT" "$host")
	export VM_HOST_CHECK
fi
"$here/native.sh" "$PORT" "$OUT" replay
MOVEMENT_DRIVER=$(realpath "$OUT/replay")
export MOVEMENT_DRIVER
test=(cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/cargo" --test replay)
"${test[@]}" --no-run
timeout -k 10 "${HARNESS_TIMEOUT:-600}" "${test[@]}" -- --show-output 2>&1 | tee "$OUT/replay.log"
grep -Fxq 'test movement ... ok' "$OUT/replay.log"
echo 'RESULT: PASS'
