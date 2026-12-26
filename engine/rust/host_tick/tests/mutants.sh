#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/host_tick/tests" "$work/src"
cp "$here/../Cargo.toml" "$work/host_tick/"
cp -r "$here/fixtures" "$here/replay.rs" "$work/host_tick/tests/"
export CARGO_TARGET_DIR=$work/target
export RUST_BACKTRACE=0
check=(cargo test --release --offline --manifest-path "$work/host_tick/Cargo.toml" --test replay)
cp "$here/../../src/host_tick.rs" "$work/src/"
"${check[@]}"
mutant() {
    local name=$1 edit=$2
    sed "$edit" "$here/../../src/host_tick.rs" > "$work/src/host_tick.rs"
    "${check[@]}" --no-run
    if "${check[@]}" >"$work/log" 2>&1 || ! grep -q '^test replay_c_fixtures \.\.\. FAILED$' "$work/log"; then
        cat "$work/log" >&2
        echo "host tick mutant failed abnormally or survived: $name" >&2
        exit 1
    fi
}
mutant residual 's/\*remainder = \*accum;/\*remainder = 0.0;/'
mutant substep 's/left > 1.0 \/ 72.0/left > 1.0 \/ 100.0/'
mutant cancellation 's/Clients | Physics if result/Clients if result/'
mutant disconnect 's/Autosave if !active/Autosave if active/'
echo 'H2 host tick: all four scheduler mutants rejected'
