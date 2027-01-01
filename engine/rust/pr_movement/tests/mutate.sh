#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Both pr_cmds ports: mutate a private engine tree. Before retirement,
# -- bash scripts/check-rust-pr-<port>.sh selected the live comparison.
set -euo pipefail
ulimit -c 0
port=$1; shift
root=$(cd "$(dirname "$0")/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export LC_ALL=C
mkdir -p "$work/engine/rust/$port" "$work/scripts"
cd "$work"
ln -s "$root/common" .
ln -s "$root/engine/"{hexen2,hexenworld,h2shared} engine/
crate=$root/engine/rust
cp -R "$crate"/{src,build.rs,Cargo.toml} engine/rust/
mkdir engine/rust/tests
cp "$crate/tests/shared_abi.rs" engine/rust/tests/
ln -s "$crate"/*.h "$crate/mathlib" engine/rust/
cp -R "$crate/$port/tests" "engine/rust/$port/"
if [[ ${1:-} == -- ]]; then
    shift
    cp "$root/scripts/check-rust-${port//_/-}.sh" scripts/
    runner=("$@")
    # Only a trace comparison or the scenario's wrong return code counts.
    mismatch=' differ: (byte|char) |^cmp: EOF | rust .*: expected [0-9]+, got [0-9]+'
else
    cp "$crate/$port/Cargo.toml" "engine/rust/$port/"
    if [[ $port == pr_builtins ]]; then
        ln -s "$crate/pr_movement" engine/rust/
    else
        cp "$crate/$port/build.rs" "engine/rust/$port/"
    fi
    runner=(cargo test --release --offline --manifest-path "engine/rust/$port/Cargo.toml")
    mismatch='^test result: FAILED'
fi
"${runner[@]}" >log 2>&1 || { cat log; exit 2; }
killed=0 survived=0
while IFS='|' read -r name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$crate/src/$port.rs" >"engine/rust/src/$port.rs"
    if "${runner[@]}" >log 2>&1; then
        echo "SURVIVED: $name"; survived=$((survived + 1))
    elif grep -Eq "$mismatch" log; then
        echo "killed: $name ($(grep -Em1 "$mismatch|panicked at" log))"
        killed=$((killed + 1))
    else
        echo "broken mutant: $name" >&2; cat log >&2; exit 2
    fi
done
echo "$port: $killed killed, $survived survived"
(( killed > 0 && survived == 0 ))
