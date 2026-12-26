#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Common mechanics for the two net_main.c extracts. The entry points choose
# their own observer and fixtures, and pass the required Cargo test names.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
else
    mkdir -p "$OUT"
fi
case $(basename "$(dirname "$here")") in
    net_dispatch_h2) port=dispatch ;;
    net_lifecycle_h2) port=lifecycle ;;
    *) exit 2 ;;
esac

compile() {
    local variant=$1 mode=$2 exe=$3 gc
    local flags=() sources=("$here/observer.c" "$engine/h2shared/common.c")
    if [[ -n ${CPPFLAGS:-} ]]; then read -r -a flags <<<"$CPPFLAGS"; fi
    case $variant in
        client) flags+=(-DGLQUAKE) ;;
        h2ded) flags+=(-DSERVERONLY) ;;
        *) echo 'set VARIANT=client or h2ded' >&2; return 2 ;;
    esac
    if [[ $port == lifecycle ]]; then sources+=("$engine/../common/qsnprint.c"); fi
    if [[ $mode == original ]]; then
        flags+=(-DGENERATE)
        sources+=("$engine/rust/net_dispatch_h2/tests/gen_fixtures.c")
    else
        if [[ $port == lifecycle && $variant == client ]]; then
            sources+=("$engine/rust/net_loop_h2_target.c")
        fi
        sources+=("$engine/rust/net_dgrm_h2_target.c" "${RUST_LIB:?set RUST_LIB to the release archive}")
    fi
    case $(uname -s) in
        Darwin) gc=-Wl,-dead_strip ;;
        *) gc=-Wl,--gc-sections ;;
    esac
    "${CC:-cc}" -std=gnu11 -O2 -Wall -D_GNU_SOURCE -ffunction-sections -fdata-sections \
        "${flags[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common" \
        "${sources[@]}" "$gc" -lm -o "$exe"
}

record() {
    local exe=$1 status=0
    "$exe" || return 1
    if [[ $port == lifecycle ]]; then
        # A dedicated server with no usable driver must terminate via Sys_Error.
        "$exe" fatal || status=$?
        if [[ $status != 7 ]]; then echo "expected Sys_Error (7), got $status" >&2; return 1; fi
    fi
}

generate() {
    local variant exe
    local variants=(client h2ded)
    if [[ -n ${VARIANT:-} ]]; then variants=("$VARIANT"); fi
    case ${1:-} in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac
    for variant in "${variants[@]}"; do
        exe="$OUT/$port-$variant-original"
        compile "$variant" original "$exe"
        record "$exe" >"$exe.txt"
        if [[ ${1:-} == --check ]]; then
            diff -u "$here/fixtures/$variant.txt" "$exe.txt"
        else
            mkdir -p "$here/fixtures"
            cp "$exe.txt" "$here/fixtures/$variant.txt"
        fi
    done
}

replay() {
    local mode=$1 status=0 test c rs
    shift
    local exe="$OUT/$port-${VARIANT:?set VARIANT=client or h2ded}"
    local opts=(--release --offline --manifest-path "$here/../Cargo.toml" --test replay --target-dir "$OUT/target")
    if [[ $VARIANT == h2ded ]]; then opts+=(--features h2ded_target); fi
    case $mode in
        '')
            OUT="$OUT" bash "$here/gen_fixtures.sh" --check
            compile "$VARIANT" archive "$exe" || exit 2
            record "$exe" >"$exe.txt"
            diff -u "$here/fixtures/$VARIANT.txt" "$exe.txt"
            ;;
        --mutant) cargo test "${opts[@]}" --no-run || exit 2 ;;
        *) echo "usage: $0 [--mutant]" >&2; exit 2 ;;
    esac
    cargo test "${opts[@]}" >"$exe.log" 2>&1 || status=$?
    cat "$exe.log"
    if [[ $status != 0 ]]; then
        # A C callback's CHECK exits the test process before libtest can
        # print its summary. Require that diagnostic or a failed Rust test.
        if grep -Eq "^test result: FAILED|^$port [[:alnum:]_]+:[0-9]+: " "$exe.log"; then exit 1; fi
        exit 2
    fi
    for test in "$@"; do grep -Fxq "test $test ... ok" "$exe.log" || exit 2; done
    if [[ $mode != --mutant ]]; then
        c=$("$exe-original" budget)
        rs=$("$exe" budget)
        awk -v c="$c" -v rs="$rs" -v port="$port" 'BEGIN {
            if (c <= 0 || rs <= 0) exit 1
            printf "H2 %s CPU: %.2fx C (limit 2x)\n", port, rs / c
            if (rs > 2 * c) exit 1
        }'
    fi
    echo "PASS: H2 network $port $VARIANT"
}
