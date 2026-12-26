#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-effects.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Keep the real C headers, host adapters and names in diagnostics on both sides.
{
    sed -n '/^int VM_ClientIndex (/p
        /^void VM_WriteText (/p
        /^\/\* Class and effect builtins\./,/^#endif \/\* class and effect builtins \*\//p' engine/h2shared/pr_cmds.c
    echo '#ifndef H2W'
    sed -n '/^static void PR_CheckEmptyString (/,/^}/p
        /^\/\* Objective and extended inventory builtins/,/^#else  \/\* H2W: \*\//p
        /^static void PF_weapon_sound(/,/^\/\* End of objective and extended inventory builtins/p' engine/h2shared/pr_cmds.c
} > "$work/builtins.inc"
sed -n '/^ex_inventory_page_t \*SV_ClientInventoryPage (/,/^}/p
    /^int INV_UpdateExItem(/,/^}/p' engine/rust/sv_main/tests/sv_main_inv_h2.c |
    sed 's/int i, j, result;/int i, result;/' > "$work/inventory.inc"

# Compare the original C builtins and wire writers with the live Rust ones.
{
    echo '#![no_std]'
    for m in c_cast pr_builtins pr_effects sizebuf msg_io strlcpy; do
        printf '#[path = "%s/engine/rust/src/%s.rs"] pub mod %s;\n' "$PWD" "$m" "$m"
    done
} > "$work/effects.rs"
rustc --edition=2021 --crate-type=lib --emit=obj -O -D warnings -C panic=abort \
    --cfg 'feature="pr_exec_live"' --cfg 'feature="sizebuf"' "$work/effects.rs" -o "$work/effects.o"

for target in listen h2ded hwsv; do
    case $target in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DH2W -DSERVERONLY -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    for side in original live; do
        if [[ $side == live ]]; then
            sources=(-DPR_EXEC_LIVE "$work/effects.o")
        else
            sources=(engine/h2shared/{msg_io,sizebuf}.c common/strlcpy.c)
        fi
        cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
            -Wall -Wextra -Werror -fsanitize=bounds -fno-sanitize-recover=bounds \
            "${flags[@]}" -Iengine/h2shared -Icommon -I"$work" \
            engine/rust/pr_effects/tests/oracle.c "${sources[@]}" \
            -Wl,--gc-sections -lm -o "$work/$side"
        "$work/$side" > "$work/$side.bin"
        # Fatal sizebuf overflows exit the process. Capture the partially
        # mutated state there, never longjmp through a Rust writer.
        fatal=(end)
        if [[ $target == hwsv ]]; then
            fatal+=(class team info turn chain bolt drill)
        fi
        for scenario in "${fatal[@]}"; do
            status=0
            "$work/$side" "$scenario" >> "$work/$side.bin" || status=$?
            [[ $status == 42 ]] || { echo "$target $side: $scenario exit $status" >&2; exit 1; }
        done
    done
    cmp "$work/original.bin" "$work/live.bin"
    echo "$target: class, effect and item state, cancellation, wire and overflow traces matched"
done
