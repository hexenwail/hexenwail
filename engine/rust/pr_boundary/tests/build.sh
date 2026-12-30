#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
lane=$1 work=$2
src=engine/rust/pr_boundary/tests

# Reuse the #1659 image builder and the unmodified C interpreter. The
# comparisons witness shutdown requests; the separate listen fixture runs
# the real shutdown/drop path without engine startup, rendering or sockets.
ln -s "$PWD/engine/h2shared/pr_exec.c" "$work/interpreter.inc"
sed -n '/^static void PR_FabsWords (/,/^}/p; /^static void PF_fabs (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/fabs.inc"
sed -n '/^void PR_SaveVMState (/,/^}/p; /^void PR_RestoreVMState (/,/^}/p' \
    engine/h2shared/pr_edict.c > "$work/switch.inc"
if [[ $lane == original ]]; then
    sed -n '/^qboolean[[:space:]]*csqc_active;/p
        /^static pr_vmstate_t.*csqc_state;/,/^static func_t.*csqc_fn_drawscores;/p
        /^static void CSQC_SwitchToCSQC (/,/^}/p
        /^static void CSQC_SwitchToServer (/,/^}/p
        /^void CL_ShutdownCSProgs (/,/^}/p
        /^void CL_AbortCSProgs (/,/^}/p
        /^qboolean CSQC_DrawHud (/,/^}/p' \
        engine/rust/pr_client/tests/original.c > "$work/csqc.inc"
else
    ln -s "$PWD/engine/hexen2/cl_csqc_boundary.inc" "$work/csqc.inc"
    rustc --edition=2021 --crate-type=lib --emit=obj -C panic=abort -O -D warnings \
        "$src/protocol.rs" -o "$work/protocol.o"
fi

{
    echo '#ifdef VM_CALLBACKS'
    sed -n '/^int ED_TryLoadFromFile (/,/^}/p' engine/h2shared/pr_edict.c
} > "$work/entities.inc"

sed -n '/^static void PF_sound (/,/^}/p; /^static void PF_starteffect (/,/^}/p' \
    engine/h2shared/pr_cmds.c > "$work/helpers-qc.inc"
sed -n '/^static void PF_makestatic (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/static.inc"
sed -n '/^int SV_ModelIndex (/,/^}/p' engine/rust/sv_spawn_hw/tests/original.c > "$work/model.inc"
sed -n '/^void PF_changeyaw (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/yaw.inc"
sed -n '/^static int PF_TryMoveToGoal (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/goal.inc"

declare -A host_checks
for target in listen h2ded hwsv; do
    cases=(resume entry inner callback effect-ok effect-bad effect-full sound-bad goal-ok goal-error)
    family=h2
    features=sv_main_sound,sv_effect_h2
    adapters=(engine/rust/{world,sv_effect_h2}_target.c)
    case $target in
        listen) host=engine/hexen2/host.c
            flags=(-DGLQUAKE -Iengine/hexen2)
            rustc --edition=2021 --crate-type lib --emit=obj -C panic=abort -O \
                engine/rust/src/host_recovery.rs -o "$work/recovery.o"
            adapters+=("$work/recovery.o")
            cases+=(image image-error) ;;
        h2ded) host=engine/hexen2/host_lifecycle.inc
            rustc --edition=2021 --crate-type lib --emit=obj -C panic=abort -O \
                engine/rust/src/host_fatal.rs -o "$work/fatal.o"
            adapters+=("$work/fatal.o")
            flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) host=engine/hexenworld/server/sv_main.c
            family=hw
            features=sv_main_hw,sv_spawn_hw,sv_multicast_hw,sv_effect_hw,world_trace_hw
            adapters=(engine/rust/{world,sv_main_hw,sv_spawn_hw,sv_multicast_hw,sv_effect_hw}_target.c)
            cases+=(model-bad)
            flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    if [[ $target != hwsv ]]; then cases+=(pursue-ok pursue-error); fi
    sed -n '/qboolean SV_RunThink (/,/^}/p' \
        "engine/rust/sv_phys/tests/sv_phys_base_$family.c" > "$work/think.inc"
    sed -n '/^void Host_Error (/,/^}/p; /^void SV_Error (/,/^}/p' "$host" > "$work/host.inc"
    cflags=(-std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections
        -Wall -Wextra -Werror "${flags[@]}" -Iengine/h2shared -Iengine/rust
        -Icommon -I"$work" '-Wl,--gc-sections')
    features+=,sv_move,sv_phys,vm_callbacks
    if [[ $lane == replay ]]; then
        features+=,pr_exec
        if [[ $target == listen ]]; then features+=,pr_client; fi
        adapters+=("$work/protocol.o")
    else
        cflags+=(-DVM_GENERATE)
    fi
    cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/rust" --features "$features"
    cc "${cflags[@]}" "$src/boundary.c" common/qsnprint.c \
        engine/rust/phys_target.c "${adapters[@]}" "$work/rust/release/libengine_rs.a" \
        -lm -o "$work/$target"
    printf '%s\n' "${cases[@]}" >"$work/$target.cases"
    if [[ $lane == original ]]; then continue; fi
    VM_HOST_CHECK=$(bash scripts/build-vm-disposition.sh "$work" "$target")
    host_checks[$target]=$VM_HOST_CHECK
    export VM_HOST_CHECK
    cc "${cflags[@]}" -DVM_CALLBACKS "$src/entities.c" \
        -o "$work/entities"
    "$work/entities"

    if [[ $target == listen ]]; then
        sed -n '/^#define[[:space:]]*PR_STRING_ALLOCSLOTS/,/^}/p
            /^const char \*VM_TryString (/,/^}/p
            /^const char \*PR_GetString (/,/^}/p; /^int PR_SetEngineString (/,/^}/p' \
            engine/h2shared/pr_edict.c > "$work/strings.inc"
        sed -n '/^static void PF_csqc_ftos (/,/^}/p; /^static void PF_csqc_print (/,/^}/p
            /^static void PF_Fixme (/,/^}/p' engine/rust/pr_client/tests/builtins_original.c > "$work/builtins.inc"
        # Exercise the real checked modal callback and its private landing pad
        # without linking the rest of the renderer or listen-host entry points.
        sed -n '/^enum host_failure /,/^void Host_Propagate (/ { /^void Host_Propagate (/!p; }
            /^#define HOST_CALLBACK(/,/^} while (0)/p
            /^int Host_TryModalMessage (/,/^}/p' engine/hexen2/host_vm.inc > "$work/modal.inc"
        cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
            --target-dir "$work/shutdown" --features sv_main_init,net_loop_h2,pr_client,strlcpy
        cc "${cflags[@]}" "$src/recovery.c" common/qsnprint.c "$work/recovery.o" \
            "$work/shutdown/release/libengine_rs.a" -lm -o "$work/recovery"
        "$work/recovery"
    fi
done
if [[ $lane == original ]]; then exit 0; fi
# A failed command or physics step cancels subsequent substeps and sends.
# The same trace fixture checks clocks and pause predicates after recovery.
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features host_tick
for variant in listen h2ded substeps; do
    host=listen
    flags=()
    case $variant in
        h2ded) host=h2ded; flags=(-DSERVERONLY) ;;
        substeps) flags=(-DFPS_20) ;;
    esac
    VM_HOST_CHECK=${host_checks[$host]}
    for mode in live checked; do
        if [[ $mode == checked ]]; then flags+=(-DVM_CALLBACKS); fi
        cc -std=gnu11 -O2 -Wall -Werror -Iengine/hexen2 -Iengine/h2shared -Iengine/rust "${flags[@]}" \
            engine/tests/host_serverframe_test.c "$work/rust/release/libengine_rs.a" -o "$work/tick"
        "$work/tick" > "$work/$variant-$mode.trace"
    done
    tail -n +3 "$work/$variant-checked.trace" | diff -u "$work/$variant-live.trace" -
    echo "$variant: command and physics cancellation, subsequent tick traces matched"
done
