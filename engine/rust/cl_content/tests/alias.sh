#!/usr/bin/env bash
# Compare complete renderer cache images, GL upload records and borrowed poses.
set -eu
here=engine/rust/cl_content/tests
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
common=(-std=gnu11 -O1 -ffunction-sections -fdata-sections "-Wl,--gc-sections"
        -Iengine/h2shared -Iengine/hexen2 -Icommon -I"$tmp")
# Isolate only the loader so that the GL and software paths can both run
# headlessly. Use the real GL warp measurement before releasing the hunk.
sed -n '/^static void Mod_ComputeAliasTriSize (.*)$/,/^}/p' engine/h2shared/gl_model.c > "$tmp/measure.inc"
sed -n '/^static void Mod_LoadAllSkins (/,/^}/p; /^static void Mod_LoadAliasModel (.*)$/,/^}/p' engine/h2shared/gl_model.c > "$tmp/alias_gl.inc"
sed -n '/^static int Mod_AliasIntervals (/,/^\/\/===/p' engine/h2shared/model.c > "$tmp/alias_soft.inc"
for mode in gl soft; do
    if [[ $mode == gl ]]; then
        flags=(-DGLQUAKE -DGL_DLSYM common/qsnprint.c)
    else
        flags=(-DWEBSOFT -DWEBQUAKE -DNO_SPLASHES)
    fi
    "$cc" "${common[@]}" "${flags[@]}" -DORIGINAL "$here/alias.c" -lm -o "$tmp/old"
    "$cc" "${common[@]}" "${flags[@]}" "$here/alias.c" "$1" -lm -o "$tmp/new"
    "$tmp/old" > "$tmp/reference"
    "$tmp/new" > "$tmp/actual"
    cmp "$tmp/reference" "$tmp/actual"
done
