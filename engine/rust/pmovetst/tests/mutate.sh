#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
# Both ports use the same release-archive gate. Run in a private copy, never
# patch the checkout. -- COMMAND selects a pre-retirement kill command.
port=$1; shift
features=$port
if [[ $port == pmove ]]; then features+=,engine_storage; fi
crate=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust" "$work/engine/hexenworld/shared"
cp "$crate/../hexenworld/shared/hufffreq.h" "$work/engine/hexenworld/shared/"
cd "$work/engine/rust"
cp -R "$crate"/{Cargo.toml,build.rs,src} .
ln -s "$crate/mathlib" .
runner=(bash "$crate/$port/tests/replay.sh")
if [[ ${1:-} == -- ]]; then shift; runner=("$@"); fi
export RUST_LIB="$work/target/release/libengine_rs.a" VM_CALLBACKS=0
export PM_MUTANT=1
check() {
    cargo build --release --offline --target-dir "$work/target" --features "$features" || return 2
    VARIANT=$1 OUT="$work/$1" "${runner[@]}"
}
for variant in client hwsv; do
    check "$variant" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }
done
count=0
failed=0
while IFS='|' read -r name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$crate/src/$port.rs" >"src/$port.rs"
    for variant in client hwsv; do
        status=0
        check "$variant" >"$work/log" 2>&1 || status=$?
        case $status in
            0) echo "SURVIVED $variant: $name"; failed=1 ;;
            1) # A failed compile/link (including an old runner's cc) cannot kill.
               if ! grep -Eq '^== (pmove|pmovetst): |test result: FAILED' "$work/log"; then
                   cat "$work/log"; exit 2
               fi
               echo "killed $variant: $name ($(grep -m1 -E 'panicked at|cmd [0-9]|query [0-9]|mismatch at' "$work/log" || true))" ;;
            *) cat "$work/log"; exit 2 ;;
        esac
    done
    count=$((count + 1))
done
echo "$port: $count controls per variant"
exit "$failed"
