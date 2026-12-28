#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# With no archive: original C only. Otherwise build the shipping adapters
# against the release archive; no original loader enters those binaries.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
out=$1
lib=${2:-}
cc=${CC:-cc}
src=engine/rust/cl_content/tests
flags=(-std=gnu11 -ffunction-sections -fdata-sections "-Wl,--gc-sections"
       -Icommon -Iengine/h2shared -Iengine/hexen2 -I"$out")
strict=(-O2 -Wall -Wextra -Werror)
if [[ -z $lib ]]; then
    loader=(-DORIGINAL common/strlcpy.c)
    alias_loader=(-DORIGINAL)
else
    loader=("$lib")
    alias_loader=("$lib")
    sed -n '/^static void Mod_FreePendingSkins (/,/^}/p; /^static void Mod_LoadAllSkins (/,/^}/p;
        /^static aliashdr_t \*Mod_UpdateAliasSkins (/,/^}/p; /^aliashdr_t \*Mod_AliasForDraw (/,/^}/p;
        /^void Mod_ReuploadAliasSkins (/,/^}/p; /^static void Mod_LoadAliasModel (.*)$/,/^}/p' engine/h2shared/gl_model.c > "$out/alias_gl.inc"
    sed -n '/\/\/ Reload alias models and sprites/,/\/\/ Reload player skins/p' engine/h2shared/gl_model.c > "$out/alias_restart.inc"
    sed -n '/^static int Mod_AliasIntervals (/,/^\/\/===/p' engine/h2shared/model.c > "$out/alias_soft.inc"
fi
# Both alias readers use the real renderer's warp measurement.
sed -n '/^static void Mod_ComputeAliasTriSize (.*)$/,/^}/p' engine/h2shared/gl_model.c > "$out/measure.inc"
for renderer in gl gles software; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        software) defs=(-DWEBQUAKE -DWEBSOFT) ;;
    esac
    "$cc" "${flags[@]}" "${strict[@]}" "${defs[@]}" "$src/dispatch.c" engine/h2shared/common.c \
        common/qsnprint.c "${loader[@]}" -lm -o "$out/core-$renderer"
    if [[ $renderer != gles ]]; then
        extra=(common/qsnprint.c)
        if [[ $renderer == software ]]; then extra=(-DNO_SPLASHES); fi
        "$cc" "${flags[@]}" -O1 "${defs[@]}" "${extra[@]}" "$src/alias.c" \
            "${alias_loader[@]}" -lm -o "$out/alias-$renderer"
    fi
    if [[ -z $lib ]]; then
        "$cc" "${flags[@]}" "${strict[@]}" "${defs[@]}" "$src/gen_fixtures.c" -o "$out/brush-$renderer"
    else
        if [[ $renderer == software ]]; then
            sed -n '/^static void Mod_SetDrawingFlags(/,/^}/p' engine/h2shared/model.c
        else
            sed -n '/^static bspx_lmlumps_t[[:space:]]*mod_lmlumps;/,/^}/p; /^static void Mod_SetDrawingFlags(/,/^}/p' engine/h2shared/gl_model.c
        fi > "$out/brush_renderer.inc"
        "$cc" "${flags[@]}" "${strict[@]}" "${defs[@]}" "$src/brush.c" engine/h2shared/common.c \
            common/{qsnprint,strlcat}.c "$lib" -lm -o "$out/brush-$renderer"
    fi
done
if [[ -n $lib ]]; then
    "$cc" -std=c11 -Wall -Wextra -Werror -Iengine/h2shared "$src/texture.c" \
        "$lib" -Wl,--gc-sections -lm -o "$out/texture"
fi
