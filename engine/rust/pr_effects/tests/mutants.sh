#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Before retirement: -- bash scripts/check-rust-pr-effects.sh
set -euo pipefail
rust=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=pr_effects
mkdir -p "$work/engine/rust/$port" "$work/scripts"
cd "$work"
ln -s "$rust/../../common" .
ln -s "$rust"/../{h2shared,hexen2,hexenworld} engine/
ln -s "$rust/sv_main" engine/rust/
cp -r "$rust/$port/tests" "engine/rust/$port/"
cp -R "$rust"/{src,build.rs,Cargo.toml} engine/rust/
if [[ ${1:-} == -- ]]; then
    shift
    cp "$rust/../../scripts/check-rust-pr-effects.sh" scripts/
    run=("$@")
    mismatch='original.bin .*live.bin differ'
else
    cp "$rust/$port"/{Cargo.toml,build.rs} "engine/rust/$port/"
    run=(cargo test --release --offline --manifest-path "engine/rust/$port/Cargo.toml")
    mismatch='^fixture mismatch:'
fi
run_case() {
    local label=$1 status=0
    "${run[@]}" >log 2>&1 || status=$?
    if [[ $label == baseline && $status == 0 ]]; then return; fi
    if [[ $label == baseline || $status != 1 && $status != 101 ]] || ! grep -Eq "$mismatch" log; then
        cat log >&2
        echo "$label: survived or failed outside trace comparison (status $status)" >&2
        exit 2
    fi
    echo "killed: $label"
}
mutant() {
    local file=${3:-$port.rs}
    sed "$2" "$rust/src/$file" > "engine/rust/src/$file"
    if cmp -s "$rust/src/$file" "engine/rust/src/$file"; then echo "missed $1" >&2; exit 2; fi
    run_case "$1"
    cp "$rust/src/$file" "engine/rust/src/$file"
}
run_case baseline
mutant siege-threshold 's/class > CLASS_DEMON/class >= CLASS_DEMON/'
mutant class-pack 's/class\.wrapping_shl(LEVEL_BITS)/class.wrapping_shl(4)/' lib.rs
mutant team-opcode 's/write_pair(msg, crate::svc_ops::HW_SVC_UPDATESIEGETEAM,/write_pair(msg, 78,/'
mutant connected 's/< connected/<= connected/'
mutant negative-slot 's/raw >= 0.0/raw >= -0.5/'
mutant clear-slot 's/slot.set_kind(0)/slot.set_kind(1)/'
mutant turn-time 's/MSG_WriteFloat(msg, time)/MSG_WriteFloat(msg, -time)/'
mutant scarab-owner 's/packed \& 0x0fff/packed \& 0x07ff/'
mutant active-bolt 's/active) \&=/active) |=/'
mutant turned-bolt 's/turned) |=/turned) \&=/'
mutant drill-angle 's/(\*angle)\[1\] = word(2)/(*angle)[1] = word(1)/'
mutant objective-mode 's/mode \& inhibit == 0/mode \& inhibit != 0/'
mutant hash 's/wrapping_mul(33)/wrapping_mul(32)/'
mutant item-count 's/\*count += 1;/*count += 2;/'
