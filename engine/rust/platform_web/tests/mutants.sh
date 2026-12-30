#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$work/engine/rust
mkdir -p "$src/src"
cp engine/rust/Cargo.toml "$src/"
cp -r engine/rust/src/{lib.rs,platform_web,platform_web.rs,launcher_env.rs} "$src/src/"
run=(bash scripts/check-rust-platform-web.sh)
if [[ ${1:-} == -- ]]; then shift; run=("$@"); fi
export WEB_RUST=$src
"${run[@]}"
bad=0
mutant() {
    local status=0 orig=engine/rust/src/$2.rs copy=$src/src/$2.rs
    sed "$3" "$orig" > "$copy"
    if cmp -s "$orig" "$copy"; then echo "invalid: $1"; exit 2; fi
    "${run[@]}" > "$work/log" 2>&1 || status=$?
    cp "$orig" "$copy"
    if ((status == 0)); then echo "survived: $1"; bad=1
    elif ! grep -Eq '^(--- |[^ ]+ .*expected status|test driver_replay \.\.\. FAILED)' "$work/log"; then
        tail -16 "$work/log" >&2; exit 2
    else echo "killed: $1"; fi
}
mutant duplicate launcher_env 's/(0\.\.n).any/(0..0).any/'
mutant saved launcher_env 's/assign(name, getenv(original.as_ptr().cast()))/assign(name, null_mut())/'
mutant restore launcher_env 's/assign((\*saved).name\[i\], value)/assign((*saved).name[i], null_mut())/'
mutant events platform_web 's/SDL_INIT_EVENTS: u32 = 0x4000/SDL_INIT_EVENTS: u32 = 0x2000/'
mutant version platform_web 's/version % 1_000/version % 10/'
mutant clipboard platform_web 's/size < capacity/size < capacity - 1/'
mutant hidden platform_web 's/if skip { 50 }/if skip { 49 }/'
mutant focus platform_web 's/if focused == 0 { 20 }/if focused == 0 { 21 }/'
mutant cap platform_web 's/fast_frames > 32/fast_frames > 33/'
mutant spin platform_web 's/minimum - dt > 0.002/minimum - dt > 0.003/'
mutant suspend platform_web 's/dt = 0.1;/dt = 0.2;/'
soft=platform_web/soft
canvas=platform_web/canvas
mutant wrap "$soft" 's/dir > 0/dir < 0/'
mutant centering "$soft" 's/(width - w) \/ 2/(width - w) \/ 3/'
mutant limit "$soft" 's/1024 \* 768/800 * 600/'
mutant scaling "$soft" 's/scale < 2.0/scale < 3.0/'
mutant aspect "$soft" 's/320.0 \/ 240.0/320.0 \/ 241.0/'
mutant alpha "$soft" 's/if i == 255/if i == 254/'
mutant rgb "$soft" 's/g as u16 >> 2/g as u16 >> 3/'
mutant mouse "$soft" 's/0x0200 | 0x0400/0x0200/'
mutant alignment "$canvas" 's/glPixelStorei(0x0cf5, 1)/glPixelStorei(0x0cf5, 4)/'
mutant opacity "$canvas" 's/\[r, g, b, 255\]/[r, g, b, 254]/'
mutant filter "$canvas" 's/(smooth != 0)/(smooth == 0)/'
mutant viewport "$canvas" 's/glViewport(x, y, w, h)/glViewport(x, y, h, w)/'
mutant draw "$canvas" 's/TRIANGLES, 0, 3/TRIANGLES, 0, 2/'
exit "$bad"
