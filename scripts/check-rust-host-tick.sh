#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# #294: nix develop .#rust-harness -c bash scripts/check-rust-host-tick.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$PWD/engine/rust/host_tick/tests
fixture=$PWD/engine/tests/host_serverframe_test.c
flags=(-std=gnu11 -Wall -Wextra -Werror -Iengine/hexen2 -Iengine/h2shared -I"$PWD/engine/rust" -I"$src")
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features host_tick
lib=$work/rust/release/libengine_rs.a
cc "${flags[@]}" -O2 engine/tests/host_tick_test.c "$lib" -o "$work/plan"
"$work/plan"

# Compare the #1662 ordered events, each host/QC clock pair and the #294
# per-render traces (including the rate, remainder and cancellation status).
# Both checked and unchecked calls are used by the VM boundary gate.
export VM_HOST_CHECK
declare -A disposition
for host in listen h2ded; do
    disposition[$host]=$(bash scripts/build-vm-disposition.sh "$work" "$host")
done
for target in listen h2ded substeps; do
    host=listen
    defs=(-DHOST_TICK_TRACES)
    case $target in
        h2ded) host=h2ded; defs+=(-DSERVERONLY) ;;
        substeps) defs+=(-DFPS_20) ;;
    esac
    VM_HOST_CHECK=${disposition[$host]}
    for mode in live checked; do
        if [[ $mode == checked ]]; then defs+=(-DVM_CALLBACKS); fi
        dir=$work/$target-$mode
        mkdir "$dir"
        cc "${flags[@]}" "${defs[@]}" -O2 "$fixture" "$lib" -o "$dir/port"
        "$dir/port" > "$dir/rust.trace"
        cc "${flags[@]}" "${defs[@]}" -DHOST_TICK_ORACLE -Og --coverage \
            -c "$fixture" -o "$dir/oracle.o"
        cc --coverage "$dir/oracle.o" -o "$dir/oracle"
        "$dir/oracle" > "$dir/c.trace"
        diff -u "$dir/c.trace" "$dir/rust.trace"
        # No NaNs in the schedule corpus; any fast-math difference is a failure.
        cc "${flags[@]}" "${defs[@]}" -DHOST_TICK_ORACLE -O2 -ffast-math \
            "$fixture" -o "$dir/fast"
        "$dir/fast" > "$dir/fast.trace"
        diff -u "$dir/c.trace" "$dir/fast.trace"
        (
            cd "$dir"
            gcov oracle.gcno > coverage.log
            oracles=(original.c.gcov original_frame.h.gcov)
            if [[ $target != h2ded ]]; then oracles+=(original_plan.h.gcov); fi
            for file in "${oracles[@]}"; do
                test -s "$file"
                if grep -E '^[[:space:]]*(#####|=====):' "$file"; then
                    echo "$target-$mode: uncovered C oracle lines in $file" >&2
                    exit 1
                fi
            done
        )
        echo "$target-$mode: $(wc -l < "$dir/c.trace") identical C/Rust host traces (IEEE and fast-math)"
    done
done

# Mutate the Rust scheduler alone. A mutant must build successfully and
# then fail an independent golden case or diverge from a component trace.
VM_HOST_CHECK=${disposition[listen]}
mutant() {
    local name=$1 edit=$2
    { echo '#![no_std]'; sed "$edit" engine/rust/src/host_tick.rs; } > "$work/mutant.rs"
    rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O \
        "$work/mutant.rs" -o "$work/mutant.o"
    cc "${flags[@]}" -DHOST_TICK_TRACES -DVM_CALLBACKS -DFPS_20 -O2 \
        "$fixture" "$work/mutant.o" -o "$work/mutant"
    local status=0
    "$work/mutant" > "$work/mutant.trace" 2> "$work/mutant.err" || status=$?
    if (( status > 1 )) || { (( status == 0 )) && cmp -s "$work/mutant.trace" "$work/substeps-checked/c.trace"; }; then
        echo "host tick mutant failed abnormally or survived: $name" >&2
        exit 1
    fi
}
mutant residual 's/\*remainder = \*accum;/\*remainder = 0.0;/'
mutant substep 's/left > 1.0 \/ 72.0/left > 1.0 \/ 100.0/'
mutant cancellation 's/Clients | Physics if result/Clients if result/'
mutant disconnect 's/Autosave if !active/Autosave if active/'
echo 'H2 host tick: all four scheduler mutants rejected'
