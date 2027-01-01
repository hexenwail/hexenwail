#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Pass -- bash tests/run_diff_harness.sh in the pre-retirement tree.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
port=sv_input_h2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/$port"
ln -s "$rust"/../../{common,scripts} "$work/"
ln -s "$rust"/../{h2shared,hexenworld,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -r "$rust"/{src,Cargo.toml,build.rs,Cargo.lock} .
ln -s "$rust"/{pr_boundary,vm_disposition.h} .
cp -r "$here" "$port/"
cd "$port"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp "$here"/../{Cargo.toml,build.rs} .
    run=(bash tests/replay.sh)
fi
export VM_CALLBACKS=1 REPLAY_MUTANT=1
run_case() {
    local label=$1 features=$port,vm_callbacks status=0
    if [[ $VARIANT == h2ded ]]; then features+=,h2ded_target; fi
    export OUT=$work/$VARIANT RUST_LIB=$work/$VARIANT/engine/release/libengine_rs.a
    cargo build --release --offline --manifest-path ../Cargo.toml --target-dir "$OUT/engine" \
        --features "$features" || exit 2
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    if [[ $label == baseline && $status == 0 ]]; then return; fi
    if [[ $label == baseline || $status != 1 ]] || ! grep -Eq '^(input case |fixture mismatch:)' "$work/log"; then
        cat "$work/log" >&2
        echo "$VARIANT $label: survived or failed outside replay (status $status)" >&2
        exit 2
    fi
    echo "killed: $VARIANT $label"
}
mutant() {
    local file=${3:-$port}.rs
    sed "$2" "$rust/src/$file" > "../src/$file"
    if cmp -s "$rust/src/$file" "../src/$file"; then echo "missed: $1" >&2; exit 2; fi
    run_case "$1"
    cp "$rust/src/$file" "../src/$file"
}
export VARIANT
for VARIANT in client h2ded; do
    run_case baseline
    mutant prefix 's/start.eq_ignore_ascii_case(prefix)/start == *prefix/'
    mutant suffix 's/CLC_FRAME => 2/CLC_FRAME => 1/'
    mutant nonfinite 's/if !angle.is_finite()/if angle.is_nan()/' msg_io
    mutant ping 's/time - timestamp/time + timestamp/'
    mutant impulse 's/if impulse != 0/if impulse >= 0/'
    mutant inventory 's/\.v\.inventory =/.v.impulse =/'
    mutant inventory-opcode 's/CLC_INV_SELECT =>/crate::clc_ops::HW_CLC_INV_SELECT =>/g'
    mutant cursor 's/if cmd == -1/if cmd == -1 || cmd == 0/'
    mutant pause 's/sv.paused == 0/sv.paused != 0/'
    mutant protocol 's/sv_protocol_userset = 1/sv_protocol_userset = 0/'
    mutant connect 's/execute_string(text, SRC_CLIENT)?;/let _ = execute_string(text, SRC_CLIENT);/'
    mutant disconnect 's/drop_client(0)?;/let _ = drop_client(0);/'
done
