#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
part=$1
case $part in
    h4a) callbacks=0 ;;
    h4b|h4c) callbacks=1 ;;
    *) exit 2 ;;
esac
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
export OUT VM_CALLBACKS=${VM_CALLBACKS:-$callbacks}
if [[ $VM_CALLBACKS == 1 ]]; then
    VM_HOST_CHECK=$(bash "$here/../../../../../scripts/build-vm-disposition.sh" "$OUT" hwsv)
    export VM_HOST_CHECK
fi
OUT=$OUT/audit bash "$here/gen_fixtures.sh" --check "$part"
bash "$here/build.sh" "$part" replay
HW_TIMEOUT=${HARNESS_TIMEOUT:-$([[ -n ${CI:-} ]] && echo 600 || echo 1200)}
export HW_PART=$part HW_PROBE="$OUT/$part-replay/probe" HW_TIMEOUT
unset HW_MUTANT_CASES
cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/cargo" \
    --test replay -- --test-threads=1 | tee "$OUT/replay.log"
grep -Fxq 'test properties ... ok' "$OUT/replay.log"
grep -Fxq 'test replay ... ok' "$OUT/replay.log"
echo 'sv_main_hw replay: PASS (200000 cases)'
echo 'RESULT: PASS'
