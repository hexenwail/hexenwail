#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the actual production archive for the caller's feature set and ABI.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${VARIANT:?}" "${RUST_LIB:?}"
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export OUT VARIANT RUST_LIB
export DGRAM_KIND=${1:-data}
key=$DGRAM_KIND-$VARIANT
modes=(release)
if [[ $DGRAM_KIND == data ]]; then modes+=(debug); fi
args=(--test-threads=1 --show-output)
tests=(frozen_trace wire_properties)
if [[ ${DGRAM_MUTANT:-0} == 1 ]]; then
    args+=(--skip cpu_budget)
else
    bash "$here/gen_fixtures.sh" --check "$DGRAM_KIND" "$VARIANT"
    tests+=(cpu_budget)
fi
for mode in "${modes[@]}"; do
    bash "$here/build.sh" rust "$DGRAM_KIND" "$VARIANT" "$mode" "$OUT/rust-$key-$mode" || exit 2
done
cargo_args=(test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/target" --test replay)
cargo "${cargo_args[@]}" --no-run || exit 2
log=$OUT/$key.log
if ! cargo "${cargo_args[@]}" -- "${args[@]}" >"$log" 2>&1; then
    cat "$log"
    # A failed compile or runner setup is never evidence of a mutant kill.
    grep -Eq '^test (frozen_trace|wire_properties|cpu_budget) \.\.\. FAILED$' "$log" || exit 2
    exit 1
fi
cat "$log"
for test in "${tests[@]}"; do
    grep -Fxq "test $test ... ok" "$log" || exit 2
done
