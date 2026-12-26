#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-image.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
{
    sed -n '/^static ddef_v7_t \*PR_ConvertV6Defs (/,/^}/p
        /^static dstatement_v7_t \*PR_ConvertV6Stmts (/,/^}/p
        /^#define BIND(member, live)/,/^#undef BIND/p
        /^void PR_SaveVMState (/,/^}/p
        /^void PR_RestoreVMState (/,/^}/p' engine/h2shared/pr_edict.c
    sed -n -E '/^static void PF_(Cos|Sin|StepFrame|advanceweaponframe|concatv|v_factor|v_factorrange) *\(/,/^}/p
        /^#define WF_/p' engine/h2shared/pr_cmds.c
} > "$work/live.inc"
sed -E '/^#define BIND\(/,/^#undef BIND/d; s/(PR_ConvertV6|PR_SaveVMState|PR_RestoreVMState|PF_)/C_\1/g' \
    "$work/live.inc" > "$work/original.inc"
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features pr_exec
for target in h2 hw; do
    flags=(-Iengine/hexen2/server -Iengine/hexen2)
    if [[ $target == hw ]]; then
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    cc -std=gnu11 -O2 -fno-strict-aliasing -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE \
        "${flags[@]}" -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_exec/tests/image_port.c \
        "$work/target/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/$target"
    "$work/$target"
done
