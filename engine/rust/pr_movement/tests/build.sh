#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$2
[[ $1 == original || $1 == production ]] || exit 2

# Use the target's own headers and actual C drivers, excluding the builtin
# tables and unrelated VM entry points. HW stuffcmd calls VM_WriteText.
awk '
    /^#define SV_NETMSG.*->message/ { print "#ifndef H2W"; macros=1 }
    macros { print; if (/^#endif/) macros=0 }
    /^#define[[:space:]]+RETURN_EDICT/ { print }
    /^void VM_WriteText / { print }
    /^static void PR_SetTrace / || /^static byte[[:space:]]+checkpvs/ { emit=1 }
    /jsHexen2 overloads #67/ { print "#ifndef H2W"; emit=1 }
    /^static void PF_(tracearea|movestep) / { end=1 }
    /^static void PF_localcmd \(void\)$/ { end=2 }
    emit { print }
    end && /^}/ { if (end==2) { getline; print } end=emit=0 }
' engine/h2shared/pr_cmds.c > "$work/builtins.inc"

live=()
if [[ $1 == production ]]; then
    rustc_flags=(--edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings)
    rustc "${rustc_flags[@]}" -o "$work/h2.o" engine/rust/pr_movement/tests/native.rs
    rustc "${rustc_flags[@]}" --cfg 'feature="world_trace_hw"' --cfg 'feature="pr_exec_live"' \
        --cfg 'feature="msg_io"' -o "$work/hw.o" engine/rust/pr_movement/tests/native.rs
fi
for target in h2 h2-checked hw; do
    if [[ $target != hw ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
        if [[ $target == h2-checked ]]; then flags+=(-DVM_CALLBACKS -Iengine/rust); fi
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    if [[ $1 == production ]]; then live=(-DPR_EXEC_LIVE "$work/${target%-checked}.o"); fi
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE \
        "${flags[@]}" -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_movement/tests/cases.c \
        "${live[@]}" -Wl,--gc-sections -o "$work/$target"
done
