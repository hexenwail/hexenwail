#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-entities.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features cl_entities,hashindex,strlcpy,mathlib --target-dir "$work"
flags=(-std=gnu11 -O2 -ffunction-sections -fdata-sections -Werror
       -DH2W_INTEGRATED -Iengine/hexen2 -Iengine/h2shared -Icommon)
for renderer in gl gles software; do
    case $renderer in
        gl) defs=(-DGLQUAKE) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        software) defs=(-DWEBSOFT -DWEBQUAKE) ;;
    esac
    cc "${flags[@]}" "${defs[@]}" engine/rust/cl_entities/tests/differential.c \
        engine/h2shared/texteff.c "$work/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/$renderer"
    printf '%s: ' "$renderer"
    "$work/$renderer"
done
