#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# With no archive, compile just the C originals. With one, exercise the actual
# PR_EXEC_LIVE wrappers and the engine's exported Rust ABI instead.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$1
live=()
if (( $# == 2 )); then live=(-DPR_EXEC_LIVE "$2"); fi
{
    sed -n '/^static ddef_v7_t \*PR_ConvertV6Defs (/,/^}/p
        /^static dstatement_v7_t \*PR_ConvertV6Stmts (/,/^}/p
        /^void PR_SaveVMState (/,/^}/p
        /^void PR_RestoreVMState (/,/^}/p' engine/h2shared/pr_edict.c
    sed -n -E '/^static void PF_(Cos|Sin|StepFrame|advanceweaponframe|concatv|v_factor|v_factorrange) *\(/,/^}/p
        /^#define WF_/p' engine/h2shared/pr_cmds.c
} > "$work/bodies.inc"
if (( $# == 2 )); then
    sed -n '/^#define BIND(member, live)/,/^#undef BIND/p' engine/h2shared/pr_edict.c > "$work/bindings.inc"
fi
for target in h2 hw; do
    flags=(-Iengine/hexen2/server -Iengine/hexen2)
    if [[ $target == hw ]]; then
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE \
        "${flags[@]}" -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_image/tests/gen_fixtures.c \
        "${live[@]}" -Wl,--gc-sections -lm -o "$work/$target"
    echo "$target"
    "$work/$target"
done
