#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Mutation check for engine/rust/src/md3mesh.rs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
engine=$(cd "$rust/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/rust/src" "$work/rust/md3mesh/tests" "$work/rust/tests" "$work/tests/md3"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/rust/tests/"
cp "$rust/src/lib.rs" "$work/rust/src/"
cp "$here/../Cargo.toml" "$work/rust/md3mesh/"
cp "$here/replay.rs" "$work/rust/md3mesh/tests/"
cp "$engine/tests/md3/quad.md3" "$work/tests/md3/"

cd "$work/rust"
replay() {
    local args=(--manifest-path md3mesh/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}

source="$rust/src/md3mesh.rs"
cp "$source" src/md3mesh.rs
replay

bad=0
mutant() {
    local rc=0
    sed "$2" "$source" > src/md3mesh.rs
    if cmp -s "$source" src/md3mesh.rs; then
        echo "no mutation: $1" >&2
        exit 2
    fi
    replay > log 2>&1 || rc=$?
    if ((rc == 0)); then
        echo "SURVIVED: $1" >&2
        bad=1
        return
    fi
    if ((rc != 1)); then
        tail -20 log >&2
        echo "INVALID (compile error): $1 ($rc)" >&2
        exit 2
    fi
    echo "killed: $1"
}

mutant range-fits-sign 's/ofs >= 0 && bytes >= 0 && ofs <= size && bytes <= size - ofs/bytes >= 0 \&\& ofs <= size \&\& bytes <= size - ofs/'
mutant range-fits-end 's/bytes <= size - ofs/bytes <= size/'
mutant md3-version 's/pub const MD3_VERSION: i32 = 15;/pub const MD3_VERSION: i32 = 16;/'
mutant md3-max-frames 's/pub const MD3_MAX_FRAMES: i32 = 1024;/pub const MD3_MAX_FRAMES: i32 = 512;/'
mutant md3-max-surfaces 's/pub const MD3_MAX_SURFACES: i32 = 32;/pub const MD3_MAX_SURFACES: i32 = 16;/'
mutant md3-max-verts 's/pub const MD3_MAX_VERTS: i32 = 4096;/pub const MD3_MAX_VERTS: i32 = 2048;/'
mutant md3-max-tris 's/pub const MD3_MAX_TRIANGLES: i32 = 8192;/pub const MD3_MAX_TRIANGLES: i32 = 4096;/'
mutant md3-max-poseverts 's/pub const MD3_MAX_POSEVERTS: i32 = 65535;/pub const MD3_MAX_POSEVERTS: i32 = 65534;/'
mutant normal-lng-lat-swap 's/let lng = (v.normal\[0\] as f32) \* SCALE;/let lng = (v.normal[1] as f32) * SCALE;/'
mutant normal-z-sign 's/cos(f64::from(lng)) as f32/-(cos(f64::from(lng)) as f32)/'
mutant surf-frame-mismatch 's/if sframes != numframes {/if false {/'
mutant surf-snext-min 's/if snext < MD3_SURFACE_SIZE/if snext < 0/'
mutant shader-first-wins 's/if shadername\[0\] == 0/if true/'
mutant too-many-tris-check 's/if totaltris > MD3_LOAD_MAX_TRIS {/if totaltris > MD3_LOAD_MAX_TRIS + 5000 {/'
mutant poseverts-ceil-check 's/if poseverts > MD3_MAX_POSEVERTS {/if poseverts >= MD3_MAX_POSEVERTS {/'
mutant scale-identity 's/write_vec3_ne(out, offset_of!(AliasHdr, scale), \[1.0, 1.0, 1.0\]);/write_vec3_ne(out, offset_of!(AliasHdr, scale), [0.0, 0.0, 0.0]);/'
mutant poseverttype-md3 's/pub const PV_MD3: i32 = 1;/pub const PV_MD3: i32 = 0;/'
mutant frame-interval 's/0.1f32/0.2f32/'
mutant frame-name-fallback 's/if out\[name_off\] == 0 {/if false {/'
mutant tri-index-clamp 's/if vi < 0 || vi >= sverts {/if vi < 0 || vi > sverts {/'
mutant cmd-run-len 's/write_i32_ne(out, cmd_off, 3);/write_i32_ne(out, cmd_off, 4);/'
mutant cmd-terminator 's/write_i32_ne(out, cmd_off, 0);/write_i32_ne(out, cmd_off, 1);/'
mutant bbox-lo 's/if lo < mins\[axis\] {/if lo > mins[axis] {/'
mutant bbox-hi 's/if hi > maxs\[axis\] {/if hi < maxs[axis] {/'
mutant bounds-both-nonnull 's/if !out_mins.is_null() && !out_maxs.is_null() {/if !out_mins.is_null() {/'
mutant print-devel-routing 's/^                    PRINT_DEVEL,$/                    PRINT_NORMAL,/'
mutant print-devel-loaded 's/^            PRINT_DEVEL,$/            PRINT_NORMAL,/'
mutant mod-load-skin-shader 's/Mod_LoadMeshSkin(ahdr, safe_name, plan.shadername.as_ptr().cast::<c_char>());/Mod_LoadMeshSkin(ahdr, safe_name, c"".as_ptr());/'

exit "$bad"
