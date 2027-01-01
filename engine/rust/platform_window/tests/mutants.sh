#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src" "$work/platform_window"
cp "$rust/src/"{lib.rs,platform_flags.rs} "$work/src"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    mkdir "$work/tests"
    cp "$rust/tests/shared_abi.rs" "$work/tests/"
    cp -r "$here/.."/{Cargo.toml,build.rs,tests} "$work/platform_window/"
    run=()
fi
cd "$work"
replay() {
    if ((${#run[@]})); then "${run[@]}"; return $?; fi
    local args=(--manifest-path platform_window/Cargo.toml --release --offline)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || return 1
}
source=$rust/src/platform_window.rs
cp "$source" src/
replay
bad=0
mutant() {
    local rc=0
    sed "$2" "$source" >src/platform_window.rs
    if cmp -s "$source" src/platform_window.rs; then echo "no mutation $1" >&2; exit 2; fi
    replay >log 2>&1 || rc=$?
    if ((rc==0));then echo "survived: $1";bad=1;return; fi
    if ((rc!=1));then tail -16 log >&2; echo "invalid: $1 ($rc)" >&2;exit 2;fi
    echo "killed: $1"
}
mutant min-height 's/const MIN: Size = size(320, 200)/const MIN: Size = size(320, 240)/'
mutant cap 's/as usize == MAX/as usize == MAX - 1/'
mutant offscreen 's/size(8192, 8192)/size(8191, 8191)/'
mutant fallback 's/position(|\&s| s == VGA)/position(|\&s| s == MIN)/'
mutant aspect 's/width.wrapping_mul(3) \/ 4/width \/ 2/'
mutant force 's/w.force = force;/w.force = 0;/'
mutant fs 's/c"-fullscreen", c"-f"/c"-fullscreen"/'
mutant library 's/\[c"--gllibrary", c"-gllibrary", c"-g"\]/[c"-g", c"-gllibrary", c"--gllibrary"]/'
mutant refresh 's/distance < delta/distance > delta/'
mutant pixels 's/(num \/ den).min(2.0).max(0.5)/(num \/ den).min(2.0).max(0.75)/'
mutant adopt 's/save != 0 \&\& fullscreen == 0/save == 0 \&\& fullscreen == 0/'
mutant reconcile 's/fullscreen } else { -1 }/fullscreen } else { 0 }/'
mutant canvas 's/canvas != 0 || (save/canvas == 2 || (save/'
mutant logical 's/\&\& logical.valid()/\&\& false/'
mutant samples 's/0, 2, 4, 8, 16, 32/0, 1, 4, 8, 16, 32/'
mutant vsync 's/(false, -1) => 0/(false, -1) => 1/'
mutant border 's/b.borderless != 0/b.borderless == 0/'
mutant gpu-only 's/if b.gpu_only != 0/if b.gpu_only == 0/'
mutant probe 's/b.named_library == 0/b.named_library != 0/'
mutant confirm 's/old.size != w.running()/old.size == w.running()/'
exit "$bad"
