#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Mutation check for engine/rust/src/mod_placeholder.rs.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/src" "$work/mod_placeholder" "$work/tests"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/tests/"
cp "$rust/src/lib.rs" "$work/src/"
cp "$here/../Cargo.toml" "$work/mod_placeholder/"
mkdir -p "$work/mod_placeholder/tests"
cp "$here/replay.rs" "$work/mod_placeholder/tests/"

cd "$work"
replay() {
    local args=(--manifest-path mod_placeholder/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}

source="$rust/src/mod_placeholder.rs"
cp "$source" src/mod_placeholder.rs
replay

bad=0
mutant() {
    local rc=0
    sed "$2" "$source" > src/mod_placeholder.rs
    if cmp -s "$source" src/mod_placeholder.rs; then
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

mutant pink-r 's/pub const PH_PINK_R: i32 = 159;/pub const PH_PINK_R: i32 = 158;/'
mutant pink-g 's/pub const PH_PINK_G: i32 = 91;/pub const PH_PINK_G: i32 = 90;/'
mutant pink-b 's/pub const PH_PINK_B: i32 = 83;/pub const PH_PINK_B: i32 = 82;/'
mutant skin-block 's/pub const PH_SKIN_BLOCK: usize = 4;/pub const PH_SKIN_BLOCK: usize = 2;/'
mutant halfsize 's/pub const PH_HALFSIZE: f32 = 16.0;/pub const PH_HALFSIZE: f32 = 8.0;/'
mutant null-pal-fallback 's/return 0;/return 1;/'
mutant exclude-255 's/while i < PH_PALETTE_COLORS {/while i < PH_PALETTE_COLORS + 1 {/'
mutant include-254 's/while i < PH_PALETTE_COLORS {/while i < PH_PALETTE_COLORS - 1 {/'
mutant tie-break 's/if bestdist < 0 || dist < bestdist {/if bestdist < 0 || dist <= bestdist {/'
mutant ident-magic "s/(b'I' as i32)/(b'J' as i32)/"
mutant alias-version 's/pub const ALIAS_VERSION: i32 = 6;/pub const ALIAS_VERSION: i32 = 8;/'
mutant scale-denom 's/(PH_HALFSIZE \* 2.0f32) \/ 255.0f32/(PH_HALFSIZE * 2.0f32) \/ 256.0f32/'
mutant scale-origin 's/let origin = -PH_HALFSIZE;/let origin = PH_HALFSIZE;/'
mutant bounding-radius 's/PH_HALFSIZE \* 1.7320508f32/PH_HALFSIZE * 1.7320500f32/'
mutant checker-parity 's/if odd != 0 { black } else { pink }/if odd == 0 { black } else { pink }/'
mutant checker-xor 's/(x \/ PH_SKIN_BLOCK) \^ (y \/ PH_SKIN_BLOCK)/(x \/ PH_SKIN_BLOCK) | (y \/ PH_SKIN_BLOCK)/'
mutant frame-name 's/b"placeholder"/b"Placeholder"/'
mutant bbox-max 's/buf\[frame_off + 4 + c\] = 255;/buf[frame_off + 4 + c] = 254;/'
mutant normal-pos-x 's/normalindex: 52/normalindex: 53/'
mutant corner-sv 's/let sv = c == 2 || c == 3;/let sv = c == 1 || c == 3;/'
mutant facesfront-tri0 's/write_i32_le(buf, t0_off, 1);/write_i32_le(buf, t0_off, 0);/'
mutant winding-tri0 's/write_i32_le(buf, t0_off + 8, (base + 1) as i32);/write_i32_le(buf, t0_off + 8, (base + 2) as i32);/'
mutant cache-guard 's/if unsafe { !PH_BUILT }/if true/'

exit "$bad"
