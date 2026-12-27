#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
part=${1:?expected inv, init or spawn}
shift
case $part in inv|init|spawn) ;; *) exit 2 ;; esac
if [[ -z ${OUT:-} ]]; then OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT; fi
export OUT MAP_PART=$part
if [[ ${1:-} == --smoke && $part == inv ]]; then
    export HARNESS_CASES=90 MAP_SMOKE=1
    cargo build --offline --release --manifest-path "$here/../../../Cargo.toml" \
        --target-dir "$OUT/target" --features sv_main_inv
    export RUST_LIB=$OUT/target/release/libengine_rs.a
elif [[ -z ${MAP_MUTATION:-} ]]; then
    unset HARNESS_CASES HARNESS_SPAWN HARNESS_SEED HARNESS_SCALE SPAWN_CONFIGS
fi
if [[ -z ${MAP_MUTATION:-} ]]; then
    OUT=$OUT/audit bash "$here/gen_fixtures.sh" --check "$part" "$@"
fi
if [[ $part == spawn && ${VM_CALLBACKS:-0} == 1 ]]; then
    VM_HOST_CHECK=$(bash "$here/../../../../../scripts/build-vm-disposition.sh" "$OUT" both)
    export VM_HOST_CHECK
fi
bash "$here/$part.sh" replay
args=()
if [[ $part != spawn ]]; then args=(frozen --exact); fi
cargo test --release --offline --manifest-path "$here/../Cargo.toml" \
    --target-dir "$OUT/cargo" --test replay -- "${args[@]}" --nocapture
echo 'RESULT: PASS'
