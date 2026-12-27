#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Pass -- bash tests/run_diff_harness.sh in the pre-retirement tree.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
port=sv_user_h2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/$port"
ln -s "$rust"/../../{common,scripts} "$work/"
ln -s "$rust"/../{h2shared,hexenworld,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -r "$rust"/{src,Cargo.toml,build.rs,Cargo.lock} .
ln -s "$rust/mathlib" .
cp -r "$here" "$port/"
cd "$port"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp "$here"/../{Cargo.toml,build.rs} .
    run=(bash tests/replay.sh)
fi
export VM_CALLBACKS=0 REPLAY_MUTANT=1
run_case() {
    local label=$1 features=$port status=0
    if [[ $VARIANT == h2ded ]]; then features+=,h2ded_target; fi
    export OUT=$work/$VARIANT RUST_LIB=$work/$VARIANT/engine/release/libengine_rs.a
    cargo build --release --offline --manifest-path ../Cargo.toml --target-dir "$OUT/engine" \
        --features "$features" || exit 2
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    if [[ $label == baseline && $status == 0 ]]; then return; fi
    if [[ $label == baseline || $status != 1 ]] || ! grep -Eq '^(case [0-9]+ type |fixture mismatch:)' "$work/log"; then
        cat "$work/log" >&2
        echo "$VARIANT $label: survived or failed outside replay (status $status)" >&2
        exit 2
    fi
    echo "killed: $VARIANT $label"
}
mutant() {
    sed "$2" "$rust/src/$port.rs" > "../src/$port.rs"
    if cmp -s "$rust/src/$port.rs" "../src/$port.rs"; then echo "missed: $1" >&2; exit 2; fi
    run_case "$1"
}
export VARIANT
for VARIANT in client h2ded; do
    cp "$rust/src/$port.rs" "../src/$port.rs"
    run_case baseline
    mutant trace 's/let n = (i + 3)/let n = (i + 2)/'
    mutant hull 's/if solid != 0 || fraction == 1.0/if solid != 0/'
    mutant steps 's/steps >= 2/steps >= 1/'
    mutant edge 's/factor \*= \*f.edgefriction/factor += *f.edgefriction/'
    mutant aot 's/^        6\.0$/        5.0/'
    mutant paladin 's/1.0 => 0.75/1.0 => 0.70/'
    mutant sinking 's/-60.0/-50.0/'
    mutant noclip 's/cmd\[2\] \* 2.0/cmd[2] * 1.0/'
    mutant teleport 's/cmd\[0\] < 0.0/cmd[0] > 0.0/'
    mutant punch 's/10.0 \* host_frametime/9.0 * host_frametime/'
    mutant waterjump 's/if \*f.time > \*p.scalar/if *f.time >= *p.scalar/'
done
