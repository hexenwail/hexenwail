#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# #1735: nix develop .#rust-harness -c bash scripts/check-rust-cl-content.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CC=${CC:-cc}
src=engine/rust/cl_content/tests
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features cl_content,strlcpy
lib=$work/rust/release/libengine_rs.a
flags=(-std=gnu11 -O2 -ffunction-sections -fdata-sections -Wall -Wextra -Werror
       -Icommon -Iengine/h2shared -Iengine/hexen2)
for renderer in gl gles software; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        software) defs=(-DWEBQUAKE -DWEBSOFT) ;;
    esac
    "$CC" "${flags[@]}" "${defs[@]}" "$src/content.c" engine/h2shared/common.c \
        common/qsnprint.c "$lib" -Wl,--gc-sections -lm -o "$work/$renderer"
    printf '%s: ' "$renderer"
    "$work/$renderer"
done
for format in alias brush texture; do
    bash "$src/$format.sh" "$lib"
done
