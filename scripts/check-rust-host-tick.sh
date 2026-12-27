#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# #294: nix develop .#rust-harness -c bash scripts/check-rust-host-tick.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$PWD/engine/rust/host_tick/tests
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features host_tick
# Exercise the production ABI and callback dispositions separately from
# the pure Rust replay. Compare the C adapter to the same frozen records.
lib=$work/rust/release/libengine_rs.a
flags=(-std=gnu11 -Wall -Wextra -Werror -Iengine/hexen2 -Iengine/h2shared -Iengine/rust -I"$src")
cc "${flags[@]}" -O2 engine/tests/host_tick_test.c "$lib" -o "$work/plan"
"$work/plan"
awk '{
    for (i=1; i<=NF; ++i) {
        if ($i ~ /^[0-9]+$/) $i=words[$i]; else words[++n]=$i
    }
    print $0
}' "$src/fixtures/host_tick.txt" > "$work/expected"
export VM_HOST_CHECK
for target in listen h2ded substeps; do
    host=listen
    defs=(-DHOST_TICK_TRACES)
    case $target in
        h2ded) host=h2ded; defs+=(-DSERVERONLY) ;;
        substeps) defs+=(-DFPS_20) ;;
    esac
    VM_HOST_CHECK=$(bash scripts/build-vm-disposition.sh "$work" "$host")
    for mode in live checked; do
        if [[ $mode == checked ]]; then defs+=(-DVM_CALLBACKS); fi
        cc "${flags[@]}" "${defs[@]}" -O2 engine/tests/host_serverframe_test.c "$lib" -o "$work/adapter"
        "$work/adapter" > "$work/$mode.trace"
    done
    n=$(wc -l < "$work/live.trace")
    sed -n "3,$((n+2))p" "$work/checked.trace" | diff -u "$work/live.trace" -
    cat "$work/checked.trace" >> "$work/actual"
done
diff -u "$work/expected" "$work/actual"

log=$work/replay.log
cargo test --offline --release --manifest-path "$src/../Cargo.toml" > "$log" || { cat "$log"; exit 1; }
for test in replay_c_fixtures tick_conservation; do
    grep -Fx "test $test ... ok" "$log"
done
bash "$src/gen_fixtures.sh" --check
bash "$src/mutants.sh"
