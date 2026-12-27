#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Replay the frozen frame drivers in Rust, then verify the real C dispatch loops.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/render_frame/tests
source engine/rust/render_frame/tests/targets.sh
bash "$src/gen_fixtures.sh" --check
cargo test --release --offline --manifest-path "$src/../Cargo.toml" \
    --target-dir "$work/replay" | tee "$work/replay.log"
for test in gl_views software_views screens loading_budget projection_and_viewer \
            scene_passes software_pages; do
    grep -Fxq "test $test ... ok" "$work/replay.log" || {
        echo "FAIL: missing render_frame replay: $test" >&2
        exit 1
    }
done

cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features render_frame
lib=$work/rust/release/libengine_rs.a
# Compile the file-private adapters without unrelated model loaders, GPU
# drivers or static initializers. Link only the production Rust archive.
sed -n '/^#define NEARCLIP/,/^}/p; /^static void R_BindLightGrid /,/^static void R_DrawMirrorTexture /p;
    /^static void R_DrawMirrorTexture /,/^}/{ /^static void R_DrawMirrorTexture /!p; };
    /^static void R_FinishView /,/^}/p; /^void R_RenderView /,/^}/p' engine/hexen2/gl_rmain.c > "$work/gl.inc"
sed -n '/^void R_SetupFrame /,/^}/p' engine/hexen2/r_misc.c > "$work/soft.inc"
sed -n '/^void R_RenderView /,/^}/p' engine/hexen2/r_main.c >> "$work/soft.inc"
sed -n '/^static qboolean SCR_LoadingBlocked /,/^}/p; /^static qboolean SCR_LoadingFrameDue /,/^}/p;
    /^static void SCR_LoadingFrameDone /,/^}/p' engine/h2shared/scr_loading.inc > "$work/loading.inc"
record_targets "$work" -I"$work" -Iengine/rust -Iengine/h2shared "$lib" -Wl,--gc-sections
for target in gl gles software websoft; do
    for driver in view screen; do
        fixture="$src/${target/websoft/software}-$driver.txt"
        diff -u "$fixture" "$work/$target-$driver.txt"
        count=$(grep -cE '^[0-9]+:' "$fixture")
        if [[ $driver == view ]]; then floor=84; else floor=181; fi
        ((count >= floor)) || { echo "FAIL: truncated $fixture" >&2; exit 1; }
        echo "$target $driver: $count frozen frame traces matched by production adapters"
    done
done
