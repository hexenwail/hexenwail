#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
mode=$1 work=$2
shift 2
# Include the unmodified interpreter so the oracle can inspect its private stack.
ln -s "$PWD/engine/h2shared/pr_exec.c" "$work/interpreter.inc"
sed -n '/^static void PR_FabsWords (/,/^}/p; /^static void PF_fabs (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/fabs.inc"
# Exercise the real image switch without linking the loader and filesystem.
sed -n '/^void PR_SaveVMState (/,/^}/p; /^void PR_RestoreVMState (/,/^}/p' \
    engine/h2shared/pr_edict.c > "$work/switch.inc"

feature=pr_exec_coverage
coverage=(-DVM_COVERAGE -fsanitize=bounds -fno-sanitize-recover=bounds)
if [[ $mode == original ]]; then
    coverage=(-DVM_GENERATE -fsanitize=bounds -fno-sanitize-recover=bounds)
fi
if [[ ${1:-} == --bench ]]; then
    feature=pr_exec
    coverage=()
    if [[ -n ${VM_GAMECODE:-} ]]; then
        coverage=(-DVM_GAMEBENCH)
    fi
elif [[ -n ${VM_GAMECODE:-} ]]; then
    coverage+=(-DVM_IMAGES)
    sed -n '/^static void PF_vlen (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/vlen.inc"
    sed -n '/^static dstatement_v7_t \*PR_ConvertV6Stmts (/,/^}/p' \
        engine/h2shared/pr_edict.c > "$work/convert.inc"
fi
if [[ -n ${VM_GAMECODE:-} ]]; then
    sed -n '/^static double PR_RoundBias (/,/^}/p; /^static void PR_RoundWords (/,/^}/p; /^static void PF_rint (/,/^}/p' \
        engine/h2shared/pr_cmds.c > "$work/round.inc"
fi
lib=()
if [[ $mode == replay ]]; then
    cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/target" --features "$feature"
    lib=("$work/target/release/libengine_rs.a")
fi
for target in h2 hw; do
    if [[ $target == h2 ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
        program=data1/progs.dat
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
        program=hw/hwprogs.dat
    fi
    if [[ -n ${VM_GAMECODE:-} && $feature == pr_exec ]]; then
        PYTHONPATH=. python3 -B engine/rust/pr_exec/tests/gamebench.py \
            "$VM_GAMECODE/$program" > "$work/game.inc"
    fi
    cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE "${flags[@]}" "${coverage[@]}" \
        -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_exec/tests/oracle.c \
        common/qsnprint.c "${lib[@]}" -Wl,--gc-sections -lm -o "$work/$target"
done
