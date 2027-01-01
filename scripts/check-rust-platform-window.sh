#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-window.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tests=engine/rust/platform_window/tests
bash "$tests/gen_fixtures.sh" --check
cargo test --offline --release --manifest-path "$tests/../Cargo.toml" | tee "$work/results"
for test in display_tables user_modes sizing recovery; do
    grep -Fqx "test platform_window::replay::$test ... ok" "$work/results"
done
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features platform_window

# Audit the complete native event stream too, including backend failures.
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
    cc "${flags[@]}" "${defines[@]}" "$source" "$work/target/release/libengine_rs.a" -lm -o "$work/port"
    "$work/port" > "$work/port.log"
    printf '%s ' "$platform" >> "$work/calls.txt"
    cksum < "$work/port.log" >> "$work/calls.txt"
done
diff -u "$tests/fixtures/calls.txt" "$work/calls.txt"
echo 'PASS: desktop, Metal and browser window adapters match recorded events' 
