#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional -- COMMAND replaces the replay (the pre-retirement measurement).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/rust" "$tmp/hexenworld/shared"
cp -R "$rust"/{src,build.rs,Cargo.toml} "$tmp/rust/"
ln -s "$rust/mathlib" "$tmp/rust/mathlib"
cp "$rust/../hexenworld/shared/hufffreq.h" "$tmp/hexenworld/shared/"
if [[ ${1:-} == -- ]]; then shift; else set -- bash "$here/replay.sh" --replay-only; fi
runner=("$@")
export VM_CALLBACKS=1 VARIANT OUT RUST_LIB
failure='^MISMATCH case |^PURSUIT: |^assertion .* failed: MISMATCH '

measure() {
    local name=$1 status=0
    OUT=$tmp/$VARIANT
    mkdir -p "$OUT"
    cargo build --quiet --release --offline --manifest-path "$tmp/rust/Cargo.toml" \
        --features "$features" --target-dir "$tmp/build" || exit 2
    RUST_LIB=$tmp/build/release/libengine_rs.a
    "${runner[@]}" >"$tmp/log" 2>&1 || status=$?
    if [[ $name == baseline && $status == 0 ]] && grep -qx 'RESULT: PASS' "$tmp/log"; then
        echo "$VARIANT baseline PASS"
    elif [[ $name != baseline && $status != 0 ]] && grep -Eq "$failure" "$tmp/log"; then
        echo "$VARIANT $name killed: $(grep -m1 -E "$failure" "$tmp/log")"
    else
        cat "$tmp/log" >&2
        echo "FAIL: $VARIANT $name (exit $status); require passing baseline and behavioral kills" >&2
        exit 2
    fi
}

mutate() {
    local file=${4:-sv_move}.rs
    FROM=$2 TO=$3 perl -0777 -pe 's/\Q$ENV{FROM}\E/$ENV{TO}/g == 1 or die "mutation must match once\n"' \
        "$rust/src/$file" >"$tmp/rust/src/$file"
    measure "$1"
    cp "$rust/src/$file" "$tmp/rust/src/$file"
}

for VARIANT in h2 hw; do
    features=sv_move,vm_callbacks
    if [[ $VARIANT == hw ]]; then features+=,world_trace_hw; fi
    measure baseline
    mutate fly-bit 'FL_FLY: i32 = 1;' 'FL_FLY: i32 = 2;' lib
    mutate swim-bit 'FL_SWIM: i32 = 2;' 'FL_SWIM: i32 = 1;' lib
    mutate ground-bit 'FL_ONGROUND: i32 = 512;' 'FL_ONGROUND: i32 = 1024;' lib
    mutate partial-bit 'FL_PARTIALGROUND: i32 = 1024;' 'FL_PARTIALGROUND: i32 = 512;' lib
    mutate ledge 'mid - trace.endpos[2] > STEP_SIZE' 'mid - trace.endpos[2] > STEP_SIZE * 2.0'
    mutate flight 'trace.fraction == 1.0 && trace.allsolid == 0' 'trace.fraction == 1.0'
    mutate trace '*g.fraction = trace.fraction;' '*g.fraction = 1.0;'
    mutate yaw 'delta > 45.0 &&' 'delta >= 45.0 &&'
    mutate diagonal '215.0' '225.0'
    mutate cancel $'actor.land(&trace);\n        if relink {\n            actor.link()?;' \
        $'actor.land(&trace);\n        if relink {\n            let _ = actor.link();'
    if [[ $VARIANT == h2 ]]; then
        mutate pursuit 'turn >= 90.0' 'turn >= 20.0' sv_pursuit
    fi
done
