#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src" "$work/render_state" "$work/tests"
cp "$rust"/tests/{shared_abi,replay_build}.rs "$work/tests/"
cp "$rust/src/lib.rs" "$work/src"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp -r "$here/.."/{Cargo.toml,tests} "$work/render_state/"
    run=(replay)
fi
cd "$work"
replay() {
    local args=(--manifest-path render_state/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}
source=$rust/src/render_state.rs
cp "$source" src/
"${run[@]}"
mutant() {
    local rc=0
    sed "$2" "$source" >src/render_state.rs
    if cmp -s "$source" src/render_state.rs; then echo "no mutation $1" >&2; exit 2; fi
    "${run[@]}" >log 2>&1 || rc=$?
    if ((rc!=1));then tail -16 log >&2; echo "survived or failed to compile: $1 ($rc)" >&2;exit 1;fi
    echo "killed: $1"
}
mutant blend 's/s.src = \[u32::MAX; 2\];/s.src = [1; 2];/'
mutant effective 's/s.effective_src\[i\] = src;/s.effective_src[i] = 1;/'
mutant index 's/if available == 0/if available <= 1/'
mutant range 's/s.near == near \&\& s.far == far/s.far == far/'
mutant offset 's/actions |= 2;/actions |= 1;/'
mutant program 's/s.known = 0;/s.known = 1;/'
mutant keep 's/if p.depth_func != 0/if p.depth_func == 0/'
mutant cube 's/0x8515\.\.=0x851a/0x8515..0x851a/'
mutant target 's/0x806f => Some(1)/0x806f => Some(0)/'
mutant uniform 's/0x8a11 => Some(\&mut ranges\[1\])/0x8a11 => None/'
mutant sort 's/if sorted { return; }/if !sorted { return; }/'
mutant depth 's/if oit != 0 { 0 } else { change(write/if oit == 0 { 0 } else { change(write/'
mutant explicit 's/input.alpha \* input.material/input.alpha/'
mutant water 's/const NATIVE: f32 = 0.33/const NATIVE: f32 = 0.32/'
mutant liquid 's/override_alpha(a.tele, 0.7)/override_alpha(a.tele, 0.6)/'
mutant alias 's/if alpha == 1 { return 0; }/if alpha == 1 { return 1; }/'
mutant sprite 's/127\.0 \/ 255\.0/128.0 \/ 255.0/'
mutant stipple 's/alpha \* 16\.0 + 0\.5/alpha * 16.0 + 0.4/'
mutant threshold 's/threshold: 0.666 \* state.alpha/threshold: 0.5 * state.alpha/'
mutant shadow 's/|| !matches!(alpha, 0 | 255)) as i32/|| !matches!(alpha, 0)) as i32/'
