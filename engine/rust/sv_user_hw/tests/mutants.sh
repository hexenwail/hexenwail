#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# In the pre-retirement tree use: tests/mutants.sh -- bash tests/run_diff_harness.sh
set -euo pipefail
cd "$(dirname "$0")/.."
rust=$(cd .. && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
ln -s "$rust/../hexenworld" "$work/"
ln -s "$rust/mathlib" "$work/rust/"
cp -r "$rust"/{src,build.rs,Cargo.toml} "$work/rust/"
export VM_CALLBACKS=1 VARIANT=hwsv OUT=$work/run RUST_LIB=$work/target/release/libengine_rs.a
run=(bash tests/replay.sh)
failure=101
if [[ ${1:-} == -- ]]; then shift; run=("$@"); failure=1; fi
check() {
    local status=0
    cargo build --release --offline -j1 --features sv_user_hw,vm_callbacks,engine_storage \
        --manifest-path "$work/rust/Cargo.toml" --target-dir "$work/target" || exit 2
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    if [[ $1 == baseline && $status == 0 ]]; then return; fi
    if [[ $1 != baseline && $status == "$failure" ]] &&
        grep -E '[(]Rust, event [0-9]+[)]: |fixture mismatch:' "$work/log"; then
        echo "killed: $1"
    else
        cat "$work/log" >&2
        echo "$1: survived or failed outside replay (status $status)" >&2
        exit 2
    fi
}
mutate() {
    local src=src/${3:-sv_user_hw}.rs
    sed "$2" "$rust/$src" > "$work/rust/$src"
    if cmp -s "$rust/$src" "$work/rust/$src"; then echo "missed: $1" >&2; exit 2; fi
    check "$1"
    cp "$rust/$src" "$work/rust/$src"
}
check baseline
mutate recovery 's/drops() < 20/drops() <= 20/'
mutate split 's/while msec > 50/while msec > 51/' msg_io
mutate seconds 's/self\.msec as f64 \* 0\.001/self.msec as f64 * 0.002/' msg_io
mutate impulse 's/part.impulse = 0/part.impulse = 1/'
mutate area 's/max > self\.dist/max >= self.dist/' world_area
mutate overlap 's/] > other\.max/] >= other.max/g' world_area
mutate waterjump 's/pmove.waterjumptime = \*host_client.*;/pmove.waterjumptime = 0.0;/'
mutate touch 's/touched\[byte\] |= bit;/touched[byte] |= 0;/'
mutate roll 's/= model_roll(/= -model_roll(/'
mutate buttons 's/(\*last).buttons = 0/(*last).buttons = 1/'
mutate cancellation 's/run_newmis()?;/if let Err(e) = run_newmis() { (*last).msec = 0; return Err(e); }/'
