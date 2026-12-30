#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
mode=$1 out=$2
# Both modes exercise the unmodified VM adapters, native layouts and inventory.
{
    sed -n '/^int VM_ClientIndex (/p
        /^void VM_WriteText (/p
        /^\/\* Class and effect builtins\./,/^#endif \/\* class and effect builtins \*\//p' engine/h2shared/pr_cmds.c
    echo '#ifndef H2W'
    sed -n '/^static void PR_CheckEmptyString (/,/^}/p
        /^\/\* Objective and extended inventory builtins/,/^#else  \/\* H2W: \*\//p
        /^static void PF_weapon_sound(/,/^\/\* End of objective and extended inventory builtins/p' engine/h2shared/pr_cmds.c
} > "$out/builtins.inc"
sed -n '/^ex_inventory_page_t \*SV_ClientInventoryPage (/,/^}/p
    /^int INV_UpdateExItem(/,/^}/p' engine/rust/sv_main/tests/sv_main_inv_h2.c |
    sed 's/int i, j, result;/int i, result;/' > "$out/inventory.inc"

case $mode in
    audit) sources=(engine/h2shared/{msg_io,sizebuf}.c common/strlcpy.c) ;;
    replay)
        {
            echo '#![no_std]'
            for m in c_cast orientation pr_builtins pr_effects sizebuf msg_io strlcpy; do
                printf '#[path = "%s/engine/rust/src/%s.rs"] pub mod %s;\n' "$PWD" "$m" "$m"
            done
        } > "$out/effects.rs"
        rustc --edition=2021 --crate-type=lib --emit=obj -O -D warnings -C panic=abort \
            --cfg 'feature="pr_exec_live"' --cfg 'feature="sizebuf"' "$out/effects.rs" -o "$out/effects.o"
        sources=(-DPR_EXEC_LIVE "$out/effects.o") ;;
    *) exit 2 ;;
esac
for target in listen h2ded hwsv; do
    case $target in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DH2W -DSERVERONLY -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror "${flags[@]}" -Iengine/h2shared -Icommon -I"$out" \
        -fsanitize=bounds -fno-sanitize-recover=bounds \
        engine/rust/pr_effects/tests/gen_fixtures.c "${sources[@]}" -Wl,--gc-sections -lm -o "$out/$target"
done
