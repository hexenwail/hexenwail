#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Mutation check for engine/rust/src/rtlights_parse.rs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/src" "$work/rtlights_parse" "$work/tests"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/tests/"
cp "$rust/src/lib.rs" "$work/src/"
cp "$here/../Cargo.toml" "$work/rtlights_parse/"
mkdir -p "$work/rtlights_parse/tests"
cp "$here/replay.rs" "$work/rtlights_parse/tests/"

cd "$work"
replay() {
    local args=(--manifest-path rtlights_parse/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}

source="$rust/src/rtlights_parse.rs"
cp "$source" src/rtlights_parse.rs
replay

bad=0
mutant() {
    local rc=0
    sed "$2" "$source" > src/rtlights_parse.rs
    if cmp -s "$source" src/rtlights_parse.rs; then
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

mutant default-light 's/pub const RTL_DEFAULT_LIGHT: f32 = 300.0;/pub const RTL_DEFAULT_LIGHT: f32 = 250.0;/'
mutant max-radius 's/pub const RTL_MAX_RADIUS: f32 = 4096.0;/pub const RTL_MAX_RADIUS: f32 = 2048.0;/'
mutant first-switch 's/pub const RTL_FIRST_SWITCH_STYLE: usize = 32;/pub const RTL_FIRST_SWITCH_STYLE: usize = 33;/'
mutant dialect-underscore 's/if key.first() == Some(&b'\''_'\'') {/if false {/'
mutant exact-light-wins 's/if !e.haslight {/if true {/'
mutant first-plight-wins 's/if !e.hasplight {/if true {/'
mutant modern-ignores-plight 's/else if e.hasplight && !modern {/else if e.hasplight {/'
mutant color-scale-check 's/if c\[0\] > 1.0 || c\[1\] > 1.0 || c\[2\] > 1.0 {/if c[0] > 1.0 {/'
mutant torch-litcolors 's/else if litcolors && rtl_torch_class(cname) {/else if rtl_torch_class(cname) {/'
mutant reach-inverse 's/RTL_FORMULA_INVERSE => 64.0f32 \* a \/ atten,/RTL_FORMULA_INVERSE => 128.0f32 * a \/ atten,/'
mutant reach-inverse2 's/RTL_FORMULA_INVERSE2 => sqrtf(8192.0f32 \* a) \/ atten,/RTL_FORMULA_INVERSE2 => sqrtf(16384.0f32 * a) \/ atten,/'
mutant reach-cap 's/if r < RTL_MAX_RADIUS {/if true {/'
mutant submodel-zero-pad 's/if name.len() < 2 || name\[0\] != b'\''\*'\'' || name\[1\] == b'\''0'\'' {/if name.len() < 2 || name[0] != b'\''*'\'' {/'
mutant submodel-bound 's/if n >= RTL_MAX_SUBMODELS {/if n > RTL_MAX_SUBMODELS {/'
mutant sun-keeps-world 's/if modern && e.sun {/if false {/'
mutant sun-anglescale 's/sun_anglescale = e.anglescale;/sun_anglescale = -1.0;/'
mutant spot-half-angle 's/e.angle \* 0.5/e.angle/'
mutant sidecar-noshadow 's/l.flags |= RTL_NOSHADOW;/;/'
mutant sidecar-modes-bit2 's/if ((v\[MODES\] as c_int) & 2) == 0 {/if false {/'
mutant contrib-backface 's/if d\[0\] \* n\[0\] + d\[1\] \* n\[1\] + d\[2\] \* n\[2\] <= 0.0 {/if d[0] * n[0] + d[1] * n[1] + d[2] * n[2] < -1e30 {/'
mutant contrib-spot 's/if c < l.spotcos {/if c > l.spotcos {/'
mutant contrib-dark 's/l.light + x/l.light - x/'
mutant contrib-reach 's/if dist >= l.radius {/if false {/'
mutant int-overflow 's/if acc > limit {/if false {/'

exit "$bad"
