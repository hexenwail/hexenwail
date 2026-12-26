#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-movement.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Use the target's own headers and the actual C drivers on both sides. Leave
# the builtin tables and unrelated VM entry points out of the link.
awk '
    /^#define SV_NETMSG.*->message/ { print "#ifndef H2W"; macros=1 }
    macros { print; if (/^#endif/) macros=0 }
    /^#define[[:space:]]+RETURN_EDICT/ { print }
    /^static void PR_SetTrace / || /^static byte[[:space:]]+checkpvs/ { emit=1 }
    /jsHexen2 overloads #67/ { print "#ifndef H2W"; emit=1 }
    /^static void PF_(tracearea|movestep) / { end=1 }
    /^static void PF_localcmd \(void\)$/ { end=2 }
    emit { print }
    end && /^}/ { if (end==2) { getline; print } end=emit=0 }
' engine/h2shared/pr_cmds.c > "$work/builtins.inc"

for target in h2 h2-checked hw; do
    if [[ $target != hw ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
        if [[ $target == h2-checked ]]; then flags+=(-DVM_CALLBACKS -Iengine/rust); fi
        cfg=()
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
        cfg=(--cfg 'feature="world_trace_hw"')
    fi
    rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings \
        "${cfg[@]}" -o "$work/movement.o" - <<EOF
#![no_std]
#[path = "$PWD/engine/rust/src/c_cast.rs"] mod c_cast;
#[path = "$PWD/engine/rust/src/pr_movement.rs"] mod pr_movement;
EOF
    for variant in c rust; do
        live=()
        if [[ $variant == rust ]]; then live=(-DPR_EXEC_LIVE "$work/movement.o"); fi
        cc -std=gnu11 -O2 -fno-strict-aliasing -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE \
            "${flags[@]}" -Iengine/h2shared -Icommon -I"$work" \
            engine/rust/pr_movement/tests/diff.c "${live[@]}" -o "$work/$variant"
        "$work/$variant" > "$work/$variant.trace"
    done
    cmp "$work/c.trace" "$work/rust.trace"
    echo "$target: movement globals, visibility, commands and host call order matched C"
done
