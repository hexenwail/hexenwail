#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$PWD/engine/rust/host_tick/tests
fixture=$PWD/engine/tests/host_serverframe_test.c
flags=(-std=gnu11 -Wall -Wextra -Werror -Iengine/hexen2 -Iengine/h2shared -I"$PWD/engine/rust" -I"$src")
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
        cc "${flags[@]}" "${defs[@]}" -DHOST_TICK_ORACLE -Og --coverage \
            -c "$fixture" -o "$dir/oracle.o"
        cc --coverage "$dir/oracle.o" -o "$dir/oracle"
        "$dir/oracle" > "$dir/c.trace"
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
        echo "$target-$mode: $(wc -l < "$dir/c.trace") C traces (IEEE and fast-math)"
    done
    # Checked adds two early cancellations and, on listen hosts, two
    # cancellation/recovery pairs. All other frames must be identical.
    n=$(wc -l < "$work/$target-live/c.trace")
    sed -n "3,$((n+2))p" "$work/$target-checked/c.trace" | diff -u "$work/$target-live/c.trace" -
done

# Preserve every hex float. Emit each distinct token literally on first
# use, then reference its one-based index. No numerical conversion in awk.
file=$src/fixtures/host_tick.txt
awk '{
    for (i=1; i<=NF; ++i) {
        if ($i in seen) $i=seen[$i]; else seen[$i]=++n
    }
    print $0
}' "$work"/{listen,h2ded,substeps}-checked/c.trace > "$work/host_tick.txt"
case ${1:-} in
    --check) diff -u "$file" "$work/host_tick.txt" ;;
    '') mkdir -p "$src/fixtures"; cp "$work/host_tick.txt" "$file" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
