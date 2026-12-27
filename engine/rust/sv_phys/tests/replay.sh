#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=engine/rust/sv_phys/tests/gen_fixtures.sh
source "$here/gen_fixtures.sh"

replay() {
    settings
    [[ ${VM_CALLBACKS:?} == 1 && -f ${RUST_LIB:?} ]] || exit 2
    mkdir -p "${OUT:?}"
    export PHYS_DRIVER="$OUT/$slice-$VARIANT"
    cc "${flags[@]}" -O2 "${sources[@]}" "$RUST_LIB" -lm -o "$PHYS_DRIVER" || exit 2
    local test=(cargo test --release --offline --manifest-path "$here/../Cargo.toml"
                --target-dir "$OUT/replay" --test replay)
    "${test[@]}" --no-run || exit 2
    "${test[@]}" -- --nocapture | tee "$OUT/tests.log" || exit 1
    grep -Fxq 'test physics ... ok' "$OUT/tests.log" || exit 2
    echo 'RESULT: PASS'
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    export PORT=sv_phys VARIANT
    if [[ ${1:-} == --push ]]; then PORT=sv_phys_push; fi
    bash "$here/gen_fixtures.sh" --check
    replay
fi
