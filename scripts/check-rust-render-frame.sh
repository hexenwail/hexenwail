#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compare the actual C dispatch loops + Rust to the pre-port C frame drivers.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/render_frame/tests
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features render_frame
lib=$work/rust/release/libengine_rs.a
# Compile the file-private adapters without unrelated model loaders, GPU
# drivers or static initializers. Both sides call exactly the same recorder.
sed -n '/^#define NEARCLIP/,/^}/p; /^static void R_BindLightGrid /,/^static void R_DrawMirrorTexture /p;
    /^static void R_DrawMirrorTexture /,/^}/{ /^static void R_DrawMirrorTexture /!p; };
    /^static void R_FinishView /,/^}/p; /^void R_RenderView /,/^}/p' engine/hexen2/gl_rmain.c > "$work/gl.inc"
sed -n '/^void R_SetupFrame /,/^}/p' engine/hexen2/r_misc.c > "$work/soft.inc"
sed -n '/^void R_RenderView /,/^}/p' engine/hexen2/r_main.c >> "$work/soft.inc"
sed -n '/^static qboolean SCR_LoadingBlocked /,/^}/p; /^static qboolean SCR_LoadingFrameDue /,/^}/p;
    /^static void SCR_LoadingFrameDone /,/^}/p' engine/h2shared/scr_loading.inc > "$work/loading.inc"
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -I"$work" -Iengine/rust -Iengine/h2shared)
for target in gl gles software websoft; do
    case $target in
        gl) defs=(-DGLQUAKE -DUSE_SDL_GPU) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES -D__EMSCRIPTEN__) ;;
        software) defs=() ;;
        websoft) defs=(-DWEBSOFT -DWEBQUAKE -D__EMSCRIPTEN__) ;;
    esac
    for driver in view screen; do
        cc "${flags[@]}" "${defs[@]}" -DORACLE "$src/$driver.c" -lm -o "$work/oracle"
        cc "${flags[@]}" "${defs[@]}" "$src/$driver.c" "$lib" -Wl,--gc-sections -lm -o "$work/port"
        "$work/oracle" > "$work/c.trace"
        "$work/port" > "$work/rust.trace"
        diff -u "$work/c.trace" "$work/rust.trace"
        echo "$target $driver: $(grep -c '^[0-9]\+:' "$work/c.trace") matching C/Rust frame traces"
    done
done
