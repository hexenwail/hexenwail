#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
mode=$1 out=$2
sed -n '/^int VM_ClientIndex (/p; /^#ifdef PR_EXEC_LIVE .* network /,/^#endif .*PR_EXEC_LIVE: network/p' \
    engine/h2shared/pr_cmds.c > "$out/network.inc"

# The C original already used Rust wire writers and info lookups. Do not
# compile the network port into the fixture generator, even as dead code.
modules=(cvar info_str msg_io sizebuf)
flags=(-DSERVERONLY -DGLQUAKE)
case $mode in
    audit) ;;
    replay) modules+=(c_cast orientation pr_builtins pr_network); flags+=(-DPR_EXEC_LIVE) ;;
    *) exit 2 ;;
esac
{
    echo '#![no_std]'
    for module in "${modules[@]}"; do
        printf '#[path = "%s/engine/rust/src/%s.rs"] pub mod %s;\n' "$PWD" "$module" "$module"
    done
} > "$out/modules.rs"
rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings \
    --cfg 'feature="pr_exec_live"' --cfg 'feature="sizebuf"' --cfg 'feature="info_str"' \
    "$out/modules.rs" -o "$out/network.o"

for target in h2 hw; do
    includes=(-Iengine/hexen2/server -Iengine/hexen2)
    if [[ $target == hw ]]; then
        includes=(-DH2W -DVM_CALLBACKS -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror "${flags[@]}" "${includes[@]}" -Iengine/h2shared -Icommon -I"$out" \
        engine/rust/pr_network/tests/gen_fixtures.c "$out/network.o" -Wl,--gc-sections -lm -o "$out/$target"
done
