#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-network.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Isolate these builtins, with the same VM macros and wire writers as the
# engine. Separate executables give the two lanes independent static state.
sed -n '/^int VM_ClientIndex (/p; /^#ifdef PR_EXEC_LIVE .* network /,/^#endif .*PR_EXEC_LIVE: network/p' \
    engine/h2shared/pr_cmds.c > "$work/network.inc"
echo '#![no_std]' > "$work/modules.rs"
for module in c_cast cvar info_str msg_io sizebuf pr_builtins pr_network; do
    printf '#[path = "%s/engine/rust/src/%s.rs"] pub mod %s;\n' "$PWD" "$module" "$module"
done >> "$work/modules.rs"
rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings \
    --cfg 'feature="pr_exec_live"' --cfg 'feature="sizebuf"' --cfg 'feature="info_str"' \
    "$work/modules.rs" -o "$work/network.o"

for target in h2 hw; do
    flags=(-Iengine/hexen2/server -Iengine/hexen2)
    if [[ $target == hw ]]; then
        flags=(-DH2W -DVM_CALLBACKS -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    for lane in oracle live; do
        if [[ $lane == live ]]; then flags+=(-DPR_EXEC_LIVE); fi
        cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
            -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE "${flags[@]}" \
            -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_network/tests/diff.c \
            "$work/network.o" -Wl,--gc-sections -lm -o "$work/$lane"
        "$work/$lane" > "$work/$lane.trace"
    done
    diff -u "$work/oracle.trace" "$work/live.trace"
    echo "$target: VM network records, map commands, water and diagnostics matched C"
done
