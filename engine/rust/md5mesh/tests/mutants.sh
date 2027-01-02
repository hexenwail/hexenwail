#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Mutation check for engine/rust/src/md5mesh.rs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
engine=$(cd "$rust/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/rust/src" "$work/rust/md5mesh/tests" "$work/rust/tests" "$work/tests/md5"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/rust/tests/"
cp "$rust/src/lib.rs" "$work/rust/src/"
cp "$here/../Cargo.toml" "$work/rust/md5mesh/"
cp "$here/replay.rs" "$work/rust/md5mesh/tests/"
cp "$engine"/tests/md5/{test,chain}.{md5mesh,md5anim} "$work/tests/md5/"

cd "$work/rust"
replay() {
    local args=(--manifest-path md5mesh/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}

source="$rust/src/md5mesh.rs"
cp "$source" src/md5mesh.rs
replay

bad=0
mutant() {
    local rc=0
    sed "$2" "$source" > src/md5mesh.rs
    if cmp -s "$source" src/md5mesh.rs; then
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

mutant max-bones 's/pub const MD5_MAX_BONES: i32 = 128;/pub const MD5_MAX_BONES: i32 = 64;/'
mutant max-verts 's/pub const MD5_MAX_VERTS: i32 = 4096;/pub const MD5_MAX_VERTS: i32 = 2048;/'
mutant max-tris 's/pub const MD5_MAX_TRIANGLES: i32 = 8192;/pub const MD5_MAX_TRIANGLES: i32 = 4096;/'
mutant max-frames 's/pub const MD5_MAX_FRAMES: i32 = 1024;/pub const MD5_MAX_FRAMES: i32 = 512;/'
mutant max-weights 's/pub const MD5_MAX_WEIGHTS: i32 = MD5_MAX_VERTS \* 16;/pub const MD5_MAX_WEIGHTS: i32 = MD5_MAX_VERTS * 8;/'
mutant pv-iqm 's/pub const PV_IQM: i32 = 2;/pub const PV_IQM: i32 = 1;/'
mutant quat-w-sign 's/-sqrtf(ww)/sqrtf(ww)/'
mutant quat-mat-xy-wz 's/2\.0f32 \* (xy - wz)/2.0f32 * (xy + wz)/'
mutant mul-mat-trans 's/+ a\[row + 3\];/;/'
mutant invert-rigid-sign 's/let d3 = -(d0 \* m\[3\]/let d3 = (d0 * m[3]/'
mutant keyword-start-boundary 's/let start_ok = p == from || bytes\[p - 1\] <= b'\'' '\'';/let start_ok = true;/'
mutant keyword-after-boundary 's/let after_ok = p + klen == bytes\.len() || bytes\[p + klen\] <= b'\'' '\'';/let after_ok = true;/'
mutant shader-before-numverts 's/if nv\.is_none_or(|nv_pos| sh_pos < nv_pos)/if true/'
mutant dup-weight-check 's/|| weights\[wi as usize\]\.bone != -1/|| false/'
mutant bad-parent-check 's/if bone\.parent >= b as i32 {/if bone.parent > b as i32 {/'
mutant top4-strict-gt 's/if w > top_w\[j\] {/if w >= top_w[j] {/'
mutant top4-sum-positive 's/if sum <= 0\.0f32 {/if sum < 0.0f32 {/'
mutant top4-absorb-255 's/if s != 255 {/if false {/'
mutant normal-winding 's/e2\[1\] \* e1\[2\] - e2\[2\] \* e1\[1\]/e1[1] * e2[2] - e1[2] * e2[1]/'
mutant normal-len-threshold 's/if len > 0\.001f32 {/if len > 0.0f32 {/'
mutant anim-path-dir-slash 's/if meshname\[dot\.\.\]\.iter()\.any(|&b| b == b'\''\/'\'' || b == b'\''\\\\'\'') {/if false {/'
mutant anim-path-len-cap 's/if dot + EXT\.len() + 1 > MAX_QPATH {/if dot + EXT.len() > MAX_QPATH {/'
mutant anim-default-rate 's/framerate = 24;/framerate = 30;/'
mutant anim-bounds-lo 's/if v\[axis\] < bounds\.mins\[axis\] {/if v[axis] > bounds.mins[axis] {/'
mutant anim-bounds-hi 's/if v\[3 + axis\] > bounds\.maxs\[axis\] {/if v[3 + axis] < bounds.maxs[axis] {/'
mutant anim-flag-tx 's/if (flags & 1) != 0 && k < numcomps {/if false {/'
mutant anim-flag-qz 's/if (flags & 32) != 0 && k < numcomps {/if false {/'
mutant scale-identity 's/write_vec3_ne(out, offset_of!(AliasHdr, scale), \[1\.0, 1\.0, 1\.0\]);/write_vec3_ne(out, offset_of!(AliasHdr, scale), [0.0, 0.0, 0.0]);/'
mutant rest-interval 's/None => (1, 1, 0\.1f32),/None => (1, 1, 0.2f32),/'
mutant bounds-both-nonnull 's/if !out_mins\.is_null() && !out_maxs\.is_null() {/if !out_mins.is_null() {/'
mutant anim-fail-print-normal 's/PRINT_NORMAL,/PRINT_DEVEL,/'
mutant mod-load-skin-shader 's/Mod_LoadMeshSkin(ahdr, safe_name, shader\.as_ptr()\.cast::<c_char>());/Mod_LoadMeshSkin(ahdr, safe_name, c"".as_ptr());/'

exit "$bad"
