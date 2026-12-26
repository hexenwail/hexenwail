#!/usr/bin/env bash
# VM differential. nix develop .#rust-harness -c bash scripts/check-rust-pr-exec.sh [--bench]
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Include the unmodified interpreter so the oracle can inspect its private stack.
ln -s "$PWD/engine/h2shared/pr_exec.c" "$work/interpreter.inc"
sed -n '/^static void PF_fabs (/,/^}/p' engine/h2shared/pr_cmds.c > "$work/fabs.inc"
# Exercise the real image switch without linking the loader and filesystem.
sed -n '/^void PR_SaveVMState (/,/^}/p; /^void PR_RestoreVMState (/,/^}/p' \
    engine/h2shared/pr_edict.c > "$work/switch.inc"

# Observe the Rust instruction stream in CI, not during paired timings.
feature=pr_exec_coverage
coverage=(-DVM_COVERAGE -fsanitize=bounds -fno-sanitize-recover=bounds)
if [[ ${1:-} == --bench ]]; then
    feature=pr_exec
    coverage=()
fi
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features "$feature"

for target in h2 hw; do
    if [[ $target == h2 ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE "${flags[@]}" "${coverage[@]}" \
        -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_exec/tests/oracle.c \
        common/qsnprint.c "$work/target/release/libengine_rs.a" \
        -Wl,--gc-sections -lm -o "$work/$target"
    "$work/$target" "$@"
done
