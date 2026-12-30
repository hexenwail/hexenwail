#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Before retirement: -- bash scripts/check-rust-pr-network.sh
set -euo pipefail
rust=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=pr_network
mkdir -p "$work/engine/rust/$port" "$work/scripts"
cd "$work"
ln -s "$rust/../../common" .
ln -s "$rust"/../{h2shared,hexen2,hexenworld} engine/
ln -s "$rust/sv_main" engine/rust/
cp -r "$rust/$port/tests" "engine/rust/$port/"
mkdir engine/rust/src
ln -s "$rust"/src/{c_cast,cvar,info_pair,info_str,msg_io,orientation,sizebuf,pr_builtins,strlcpy}.rs engine/rust/src/
source_rs=engine/rust/src/$port.rs
cp "$rust/src/$port.rs" "$source_rs"
if [[ ${1:-} == -- ]]; then
    shift
    cp "$rust/../../scripts/check-rust-pr-network.sh" scripts/
    run=("$@")
    mismatch='^--- .*oracle.trace'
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
    sed "$2" "$rust/src/$port.rs" > "$source_rs"
    if cmp -s "$rust/src/$port.rs" "$source_rs"; then echo "missed $1" >&2; exit 2; fi
    run_case "$1"
}
run_case baseline
mutant signon-reserve 's/(signon, 1024)/(signon, 512)/'
mutant wide-angle 's/MSG_WriteFloat(buf, value)/MSG_WriteFloat(buf, -value)/'
mutant static-reserve 's/else { 27 }/else { 26 }/'
mutant static-scale 's/scale as f64 \* 100.0/scale as f64 * 90.0/'
mutant spawn-tail 's/src, dst, count);/src, dst, count - 1);/'
mutant repeat-map 's/\*issued = 1;/*issued = 0;/'
mutant localinfo 's/\*result == 0/*result != 0/'
mutant plaque-opcode 's/MSG_WriteByte(buf, 51)/MSG_WriteByte(buf, 50)/'
mutant rain-height 's/\*max.add(2)/\*max.add(1)/'
mutant explosion-radius 's/cvt_c(radius)/cvt_c(radius + 1.0)/'
mutant gasp-threshold 's/< now + 9.0/<= now + 9.0/'
mutant drown-cap 's/\*fields.dmg = 10.0;/*fields.dmg = 9.0;/'
mutant lava-delay 's/exposed { 0.2 }/exposed { 0.3 }/'
mutant drag 's/-0.8 \* w.level/-0.7 * w.level/'
