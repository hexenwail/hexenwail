#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared by the two pr_edict.c suites. Input: name|from|to (literal, unique).
set -euo pipefail
port=$1
shift
crate=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust" "$work/hexenworld/shared"
cp -R "$crate"/{Cargo.toml,build.rs,src} "$work/rust/"
cp "$crate/../hexenworld/shared/hufffreq.h" "$work/hexenworld/shared/"
export RUST_LIB=$work/rust/target/release/libengine_rs.a
export CARGO_TARGET_DIR=$work/replay
if (($#)); then
    [[ $1 == -- && $# -gt 1 ]] || exit 2
    shift
    run=("$@") # historical runner uses RUST_LIB, exits 2 on build failure
else
    cargo_test=(cargo test --offline --release --manifest-path "$crate/$port/Cargo.toml")
    run=("${cargo_test[@]}")
fi
original=$crate/src/$port.rs
src=$work/rust/src/$port.rs
killed=0 survived=0
while IFS='|' read -r name from to; do
    if [[ $name != baseline ]]; then
        FROM=$from TO=$to perl -0777 -pe '
            die "expected one match\n" unless s/\Q$ENV{FROM}\E/$ENV{TO}/g == 1;
        ' "$original" >"$src"
        if cmp -s "$src" "$original"; then echo "unchanged: $name" >&2; exit 2; fi
    fi
    cargo build --quiet --release --offline --manifest-path "$work/rust/Cargo.toml" \
        --target-dir "$work/rust/target" --features pr_exec_live || exit 2
    if (($# == 0)); then "${cargo_test[@]}" --no-run -q || exit 2; fi
    status=0
    "${run[@]}" </dev/null >"$work/log" 2>&1 || status=$?
    if [[ $name == baseline ]]; then
        if ((status)); then cat "$work/log" >&2; exit 2; fi
        echo 'baseline passed'
    elif ((status == 0)); then
        echo "survived: $name"; ((++survived))
    elif ((status == 101 || ($# && (status == 1 || status == 134 || status == 139)))); then
        echo "killed: $name (exit $status)"
        ((++killed))
    else
        cat "$work/log" >&2; exit 2
    fi
done
echo "$port: $killed killed, $survived survived"
((killed && !survived))
