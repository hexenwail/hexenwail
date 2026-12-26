#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-render-vis.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features render_vis
lib=$work/rust/release/libengine_rs.a
flags=(-std=gnu11 -O3 -Wall -Wextra -Werror -ffp-contract=off -fno-strict-aliasing
       -ffunction-sections -fdata-sections -Icommon -Iengine/hexen2 -Iengine/h2shared)
for renderer in gl gles websoft; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        websoft) defs=(-DWEBSOFT -DWEBQUAKE) ;;
    esac
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" engine/rust/render_vis/tests/diff.c \
        engine/h2shared/mathlib.c "$lib" -Wl,--gc-sections -lm -o "$work/$renderer"
    printf '%s: ' "$renderer"
    "$work/$renderer"
done
