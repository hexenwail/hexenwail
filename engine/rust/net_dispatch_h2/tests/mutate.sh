#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared by the dispatch and lifecycle controls. Never mutate the checkout.
# An optional -- command replaces the per-variant replay. It must exit 1
# only for a runtime mismatch, never for a build or infrastructure failure.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
port=$(basename "$(dirname "$here")")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/$port"
ln -s "$rust/../../common" "$work/common"
ln -s "$rust"/../{hexenworld,h2shared,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -R "$rust/src" .
cp "$rust"/{Cargo.toml,build.rs} .
mkdir tests
cp "$rust/tests/shared_abi.rs" tests/
ln -s "$rust"/net_*_target.[ch] .
ln -s "$rust/net_main_h2" .
if [[ $port == net_dispatch_h2 ]]; then
    ln -s "$rust/net_lifecycle_h2" .
else
    mkdir net_dispatch_h2
    cp -R "$rust/net_dispatch_h2/tests" net_dispatch_h2/
fi
cp -R "$here" "$port/"
if [[ ${1:-} == -- ]]; then
    shift
    archive=1
    runner=("$@")
else
    archive=0
    cp "$rust/$port/Cargo.toml" "$port/"
    runner=(bash "$port/tests/replay.sh" --mutant)
fi
export VM_CALLBACKS=0
trial() {
    local variant features status failed=0
    for variant in client h2ded; do
        if [[ $archive == 1 ]]; then
            features=$port
            if [[ $variant == h2ded ]]; then features+=,h2ded_target; fi
            cargo build --release --offline --target-dir "$work/target-$variant" \
                --features "$features" || return 2
            export RUST_LIB="$work/target-$variant/release/libengine_rs.a"
        fi
        status=0
        VARIANT=$variant OUT="$work/$variant" "${runner[@]}" || status=$?
        case $status in
            0) ;;
            1) failed=1 ;;
            *) return 2 ;;
        esac
    done
    return "$failed"
}
trial
killed=0
mutant() {
    local label=$1 edit=$2 status=0
    local src=src/$port.rs
    sed "$edit" "$rust/$src" >"$src"
    if cmp -s "$rust/$src" "$src"; then echo "missed edit: $label" >&2; exit 2; fi
    trial >"$work/log" 2>&1 || status=$?
    if [[ $status != 1 ]]; then
        cat "$work/log" >&2
        echo "mutant $label survived or failed to build ($status)" >&2
        exit 1
    fi
    echo "killed: $label"
    killed=$((killed + 1))
}
