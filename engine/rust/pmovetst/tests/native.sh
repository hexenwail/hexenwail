#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
# The original pair and production pair run in separate executables.
# Keep the same mathlib dependency the two live callers shared.
port=$1
mode=$2
shift 2
crate=$(cd "$(dirname "$0")/../.." && pwd)
engine=$(cd "$crate/.." && pwd)
shared=$engine/hexenworld/shared
here=$crate/$port/tests
fixture=$here/fixtures/records.txt
mkdir -p "$here/fixtures"
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

build() {
    local variant=$1 target=$2
    local -a flags sources
    case $variant in
        client) flags=(-DGLQUAKE -DH2W_INTEGRATED -I"$engine/hexen2") ;;
        hwsv) flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$shared") ;;
        *) echo 'set VARIANT=client or VARIANT=hwsv' >&2; exit 2 ;;
    esac
    flags+=(-I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -O2 -Wall
            -Wno-unused-function -fno-fast-math -ffp-contract=off)
    sources=("$here/gen_fixtures.c")
    if [[ $target == original ]]; then
        sources+=("$shared/pmove.c" "$shared/pmovetst.c" "$OUT/math/release/libengine_rs.a")
    else
        flags+=(-DREPLAY)
        if [[ $port == pmove ]]; then
            sources+=("$crate/pmove_target.c")
        else
            # The caller of the isolated query port is still real pmove.c.
            sources+=("$shared/pmove.c")
        fi
        sources+=("$crate/pmovetst_target.c")
        if [[ ${PM_MUTANT:-0} == 1 ]]; then
            # Only Rust changes inside one private, single-variant OUT.
            if [[ ! -e $OUT/gen_fixtures.o ]]; then
                (cd "$OUT" && cc "${flags[@]}" -c "${sources[@]}") || exit 2
            fi
            sources=("$OUT"/*.o)
        fi
        sources+=("${RUST_LIB:?set RUST_LIB to the production archive}")
    fi
    case $(uname -s) in
        Darwin) flags+=('-Wl,-dead_strip') ;;
        *) flags+=('-Wl,--gc-sections') ;;
    esac
    cc "${flags[@]}" "${sources[@]}" -lm -o "$OUT/$target-$variant" || exit 2
}

if [[ $mode == generate ]]; then
    cargo build --release --offline --features mathlib --manifest-path "$crate/Cargo.toml" \
        --target-dir "$OUT/math"
    variants=(client hwsv)
    if [[ -n ${VARIANT:-} && ${1:-} == --check ]]; then variants=("$VARIANT"); fi
    for variant in "${variants[@]}"; do
        build "$variant" original
        timeout 30 "$OUT/original-$variant" >"$OUT/$variant.txt"
        case ${1:-} in
            --check) diff -u "$fixture" "$OUT/$variant.txt" ;;
            '') ;;
            *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;;
        esac
    done
    if [[ $# == 0 ]]; then
        diff -u "$OUT/client.txt" "$OUT/hwsv.txt"
        cp "$OUT/client.txt" "$fixture"
    fi
    exit 0
fi

: "${VARIANT:?set VARIANT=client or VARIANT=hwsv}"
tests=(frozen geometry)
args=(--test-threads=1 --show-output)
if [[ ${PM_MUTANT:-0} == 1 ]]; then
    args+=(--skip native::cpu_budget)
else
    OUT=$OUT VARIANT=$VARIANT bash "$here/gen_fixtures.sh" --check
    tests+=(native::cpu_budget)
fi
build "$VARIANT" production
export PM_DRIVER="$OUT/production-$VARIANT" PM_ORIGINAL="$OUT/original-$VARIANT"
test_cmd=(cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/tests")
"${test_cmd[@]}" --no-run || exit 2
"${test_cmd[@]}" -- "${args[@]}" >"$OUT/replay.log" 2>&1 || {
    cat "$OUT/replay.log"
    exit 1
}
cat "$OUT/replay.log"
for test in "${tests[@]}"; do
    grep -Fxq "test $test ... ok" "$OUT/replay.log" || exit 2
done
