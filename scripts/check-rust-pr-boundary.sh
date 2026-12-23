#!/usr/bin/env bash
# #1667: nix develop .#rust-harness -c bash scripts/check-rust-pr-boundary.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/pr_boundary/tests

# Reuse the #1659 image builder and the unmodified C interpreter. The
# comparisons witness shutdown requests; the separate listen fixture runs
# the real shutdown/drop path without engine startup, rendering or sockets.
ln -s "$PWD/engine/h2shared/pr_exec.c" "$work/interpreter.inc"
sed -n '/^void PR_SaveVMState (/,/^}/p; /^void PR_RestoreVMState (/,/^}/p' \
    engine/h2shared/pr_edict.c > "$work/switch.inc"
sed -n '/^qboolean[[:space:]]*csqc_active;/p
    /^static pr_vmstate_t.*csqc_state;/,/^static func_t.*csqc_fn_drawscores;/p
    /^static void CSQC_SwitchToCSQC (/,/^}/p
    /^static void CSQC_SwitchToServer (/,/^}/p
    /^void CL_ShutdownCSProgs (/,/^}/p
    /^void CL_AbortCSProgs (/,/^}/p
    /^qboolean CSQC_DrawHud (/,/^}/p' \
    engine/hexen2/cl_csqc.c > "$work/csqc.inc"
rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings \
    "$src/protocol.rs" -o "$work/protocol.o"

for target in listen h2ded hwsv; do
    cases=(resume entry inner callback)
    case $target in
        listen) host=engine/hexen2/host.c
            flags=(-Iengine/hexen2)
            cases+=(image image-error) ;;
        h2ded) host=engine/hexen2/server/host.c
            flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) host=engine/hexenworld/server/sv_main.c
            flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    sed -n '/^void Host_Error (/,/^}/p; /^void SV_Error (/,/^}/p' "$host" > "$work/host.inc"
    cflags=(-std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections
        -Wall -Wextra -Werror -DGLQUAKE "${flags[@]}" -Iengine/h2shared -Icommon
        -I"$work" -Wl,--gc-sections)
    cc "${cflags[@]}" "$src/boundary.c" "$work/protocol.o" common/qsnprint.c \
        -lm -o "$work/$target"

    for test in "${cases[@]}"; do
        # Each lane gets a fresh process. 77 is reserved for the checked
        # Sys_Error sink; neither a failed CHECK nor a signal can pass.
        expected=0
        if [[ $target != listen && $test != resume ]]; then expected=77; fi
        for lane in c protocol; do
            status=0
            "$work/$target" "$lane" "$test" > "$work/$lane.trace" 2>&1 || status=$?
            if (( status != expected )); then
                cat "$work/$lane.trace" >&2
                echo "$target $test $lane: expected $expected, got $status" >&2
                exit 1
            fi
        done
        diff -u "$work/c.trace" "$work/protocol.trace"
    done
    echo "$target: VM boundary matched C (${cases[*]})"

    if [[ $target == listen ]]; then
        sed -n '/^void Host_ShutdownServer *(/,/^}/p; /^void SV_DropClient *(/,/^}/p
            /^#include "host_shutdown.inc"/p' \
            "$host" > "$work/shutdown.inc"
        sed -n '/^#define[[:space:]]*PR_STRING_ALLOCSLOTS/,/^}/p
            /^const char \*PR_GetString (/,/^}/p; /^int PR_SetEngineString (/,/^}/p' \
            engine/h2shared/pr_edict.c > "$work/strings.inc"
        sed -n '/^static void PF_csqc_ftos (/,/^}/p; /^static void PF_csqc_print (/,/^}/p
            /^static void PF_Fixme (/,/^}/p' engine/h2shared/pr_csqc.c > "$work/builtins.inc"
        cc "${cflags[@]}" "$src/recovery.c" common/qsnprint.c -lm -o "$work/recovery"
        "$work/recovery"
    fi
done
