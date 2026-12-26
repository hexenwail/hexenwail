#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Source from the repository root. Use the same ABI and floating-point
# options for the original client and the client calling the Rust archive.
src=engine/rust/cl_entities/tests
flags=(-std=gnu11 -O2 -ffp-contract=off -ffunction-sections -fdata-sections -Werror
       -DH2W_INTEGRATED -Iengine/hexen2 -Iengine/h2shared -Icommon)

target() {
    case $1 in
        gl) defs=(-DGLQUAKE) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        software) defs=(-DWEBSOFT -DWEBQUAKE) ;;
    esac
}

build_adapters() {
    local renderer
    for renderer in gl gles software; do
        target "$renderer"
        cc "${flags[@]}" "${defs[@]}" -c "$src/adapter.c" -o "$1/$renderer.o"
        cc "${flags[@]}" "${defs[@]}" -c engine/h2shared/texteff.c -o "$1/$renderer-texteff.o"
    done
}
