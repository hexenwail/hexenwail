#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Only the generator links the old C implementations. Cargo and the production
# archive get the real GL adapter, SDL/Vulkan recorders and live format tables.
set -euo pipefail
mode=$1 feature=$2 work=$3
cd "${LOADER_ROOT:-$(dirname "$0")/../../../..}"
src=tools/platform_loader
sdl_flags=$(pkg-config --cflags sdl3)
read -ra sdl <<< "$sdl_flags"
flags=(-Wall -Werror -ffunction-sections -fdata-sections
       -Iengine/hexen2 -Iengine/h2shared -Icommon -I"$work" -I"$src"
       -DGLQUAKE -DSDLQUAKE -DGL_DLSYM -D_GNU_SOURCE=1 -D_REENTRANT "${sdl[@]}")
if [[ $feature == platform_vulkan ]]; then flags+=(-DUSE_SDL_GPU); fi
link=('-Wl,--gc-sections')
if [[ $(uname -s) == Darwin ]]; then link=('-Wl,-dead_strip'); fi
vk=("$src/vulkan.c")
if [[ $mode == generate ]]; then
    flags+=(-DREFERENCE)
    sed -n '/^typedef void (APIENTRY \*rp_.*_fn)/p' engine/h2shared/gl_programcache.h > "$work/cache_types.inc"
else
    # Only the Vulkan ABI declarations precede the original format tables.
    sed '/^\/\* The depth formats SDL_GPU/,$d' "$src/original_vk.inc" > "$work/vk_types.inc"
    vk+=(engine/h2shared/rg_device.c)
fi
if [[ $mode == cargo ]]; then
    objects=()
    files=(scripts/gl_loader_test.c)
    if [[ $feature == platform_vulkan ]]; then files+=("${vk[@]}"); fi
    for file in "${files[@]}"; do
        object=$work/${file##*/}.o
        cc "${flags[@]}" -DLOADER_REPLAY -c "$file" -o "$object"
        objects+=("$object")
    done
    ar rcs "$work/libloader.a" "${objects[@]}"
    exit 0
fi
if [[ $mode == archive ]]; then link+=("$work/target/release/libengine_rs.a"); fi
cc "${flags[@]}" scripts/gl_loader_test.c "${link[@]}" -o "$work/gl"
"$work/gl" > "$work/$feature.txt"
if [[ $feature == platform_vulkan ]]; then
    cc "${flags[@]}" "${vk[@]}" "${link[@]}" -o "$work/vk"
    "$work/vk" > "$work/vk.txt"
fi
