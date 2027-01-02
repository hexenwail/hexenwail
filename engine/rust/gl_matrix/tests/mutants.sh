#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Mutation check for engine/rust/src/gl_matrix.rs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/src" "$work/gl_matrix" "$work/tests"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/tests/"
cp "$rust/src/lib.rs" "$work/src/"
cp "$here/../Cargo.toml" "$work/gl_matrix/"
mkdir -p "$work/gl_matrix/tests"
cp "$here/replay.rs" "$work/gl_matrix/tests/"

cd "$work"
replay() {
    local args=(--manifest-path gl_matrix/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}

source="$rust/src/gl_matrix.rs"
cp "$source" src/gl_matrix.rs
replay

bad=0
mutant() {
    local rc=0
    sed "$2" "$source" > src/gl_matrix.rs
    if cmp -s "$source" src/gl_matrix.rs; then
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

mutant stack-depth 's/pub const MAT_STACK_DEPTH: usize = 8;/pub const MAT_STACK_DEPTH: usize = 7;/'
mutant mode-check 's/if self.current_mode == GL_MAT_PROJECTION/if self.current_mode != GL_MAT_PROJECTION/'
mutant proj-over-bound 's/if self.proj_depth >= MAT_STACK_DEPTH - 1/if self.proj_depth >= MAT_STACK_DEPTH - 2/'
mutant mv-over-bound 's/if self.mv_depth >= MAT_STACK_DEPTH - 1/if self.mv_depth >= MAT_STACK_DEPTH - 2/'
mutant proj-over-msg 's/GL_PushMatrix: projection stack overflow/GL_PushMatrix: projection overflow/'
mutant mv-over-msg 's/GL_PushMatrix: modelview stack overflow/GL_PushMatrix: modelview overflow/'
mutant proj-under-msg 's/GL_PopMatrix: projection stack underflow/GL_PopMatrix: projection underflow/'
mutant mv-under-msg 's/GL_PopMatrix: modelview stack underflow/GL_PopMatrix: modelview underflow/'
mutant zero-axis 's/if len == 0.0 {/if len < 0.0 {/'
mutant rad-scale 's/\/ 180.0;/\/ 360.0;/'
mutant ic-term 's/let ic = 1.0f32 - c;/let ic = 1.0f32 + c;/'
mutant scalef-row3 's/m\[3\] \*= x;/m[3] *= 1.0;/'
mutant ortho-z 's/-2.0 \/ (zfar - znear)/2.0 \/ (zfar - znear)/'
mutant frustum-clip-branch 's/if clipcontrol_able {/if !clipcontrol_able {/'
mutant frustum-rz-p22 's/znear \/ (zfar - znear)/-znear \/ (zfar - znear)/'
mutant frustum-fz-p23 's/-2.0 \* zfar \* znear/2.0 * zfar * znear/'
mutant mvp-order 's/mat4_multiply(&self.projection\[self.proj_depth\], &self.modelview\[self.mv_depth\])/mat4_multiply(\&self.modelview[self.mv_depth], \&self.projection[self.proj_depth])/'
mutant apply-trans-x 's/m\[12\] += m\[0\] \* x/m[12] -= m[0] * x/'
mutant apply-scale-y 's/m\[4\] \*= sy;/m[4] *= sx;/'
mutant transpose-col 's/m\[0\], m\[4\], m\[8\], m\[12\],/m[0], m[1], m[2], m[3],/'

exit "$bad"
