#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# nix develop -c bash scripts/check-rust-platform-loader.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=tools/platform_loader
read -ra sdl <<< "$(pkg-config --cflags sdl3)"
flags=(-Wall -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections
       -Iengine/hexen2 -Iengine/h2shared -Icommon -I"$work" -I"$src"
       -DGLQUAKE -DSDLQUAKE -DGL_DLSYM -D_GNU_SOURCE=1 -D_REENTRANT "${sdl[@]}")
sed -n '/^typedef void (APIENTRY \*rp_.*_fn)/p' engine/h2shared/gl_programcache.h > "$work/cache_types.inc"
archive="$work/target/release/libengine_rs.a"
for feature in platform_loader platform_vulkan; do
    gpu=()
    if [[ $feature = platform_vulkan ]]; then gpu=(-DUSE_SDL_GPU); fi
    cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/target" --features "$feature"
    # Run the startup diagnostics and the full lookup/failure matrix with
    # each resolver. No SDL library, window, driver or game data is required.
    cc "${flags[@]}" "${gpu[@]}" -DREFERENCE scripts/gl_loader_test.c -o "$work/reference"
    cc "${flags[@]}" "${gpu[@]}" scripts/gl_loader_test.c "$archive" -o "$work/port"
    "$work/reference" > "$work/reference.log"
    "$work/port" > "$work/port.log"
    diff -u "$work/reference.log" "$work/port.log"
    echo "PASS: $feature GL path selection, diagnostics, lookup order and dispatch state"
done
# The live SDL/VkFormat pairs come from rg_device.c; section GC drops the
# rest of the renderer. Both probes share one recording Vulkan implementation.
cc "${flags[@]}" -DUSE_SDL_GPU "$src/vulkan.c" engine/h2shared/rg_device.c "$archive" -o "$work/vulkan"
"$work/vulkan" reference > "$work/reference.log"
"$work/vulkan" port > "$work/port.log"
diff -u "$work/reference.log" "$work/port.log"
echo 'PASS: Vulkan instance and symbol lifetime, device limits, format masks and largePoints'
