#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-persist.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --manifest-path engine/rust/Cargo.toml --offline --release \
    --features pr_exec_live --target-dir "$work/target"
for target in h2 hw; do
    if [[ $target == h2 ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    for side in oracle live; do
        live=()
        if [[ $side == live ]]; then
            live=(-DPR_EXEC_LIVE "$work/target/release/libengine_rs.a")
        fi
        cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
            -DSERVERONLY -DGLQUAKE "${flags[@]}" -Iengine/h2shared -Icommon \
            engine/rust/pr_persist/tests/dictionary.c engine/h2shared/common.c \
            common/qsnprint.c common/strlcpy.c "${live[@]}" \
            -Wl,--gc-sections -lm -o "$work/$side"
        "$work/$side" > "$work/$side.trace"
    done
    diff -u "$work/oracle.trace" "$work/live.trace"
    echo "PASS: $target $(grep -c '^case ' "$work/live.trace") dictionary traces"
done
