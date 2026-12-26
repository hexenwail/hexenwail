#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-window.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features platform_window

# Compile the live adapters with the same recording SDL and renderer as the
# frozen C implementation. No driver, actual GL context or game data needed.
sed -n -E '
/^static void VID_ReadDisplay /,/^}/p
/^static int VID_Fullscreen /,/^#endif/p
/^(static )?(void|int|float) VID_(StoreConWidth|RecalcInterfaceSize|ConWidth|AutoConScale|ChangeConsize|PixelAspect|Changed_f|MirrorFullscreen_f|ModeCvar_f|SyncCvars|GPUActive|ApplyVSync|ReportRequest|ApplyFullscreen|AdoptWindowSize|AdoptFullscreen|AdoptResize|SetMode|ChangeVideoMode|Restart_f|Test_f|PrepareModes|Configure|SwitchWindow|ToggleFullscreen|MenuInit|MenuApply|MenuReset|MenuAdjustWindowMode|MenuAdjustAspect|MenuAdjustResolution|MenuAdjustMultisample|MenuAdjustVSync) /,/^}/p
/^qboolean VID_Menu(WindowModePending|NeedApply) /,/^}/p
/^static void VID_Startup /,/^}/p
/^void[[:space:]]+VID_Shutdown /,/^}/p
' engine/h2shared/gl_vidsdl.c > "$work/live.inc"
flags=(-std=gnu11 -Wall -Wextra -Werror -O2 -I"$work" -Iengine/h2shared '-Wl,--gc-sections')
source=tools/platform_window/window.c
for platform in desktop metal browser; do
    defines=()
    case $platform in
        metal) defines=(-DRG_ONLY) ;;
        browser) defines=(-D__EMSCRIPTEN__ -DUSE_GLES) ;;
    esac
    cc "${flags[@]}" "${defines[@]}" -DREFERENCE "$source" -o "$work/reference"
    cc "${flags[@]}" "${defines[@]}" "$source" "$work/target/release/libengine_rs.a" -lm -o "$work/port"
    "$work/reference" > "$work/reference.log"
    "$work/port" > "$work/port.log"
    diff -u "$work/reference.log" "$work/port.log"
    echo "PASS: $platform window creation, display selection, resize, restart and recovery"
done
