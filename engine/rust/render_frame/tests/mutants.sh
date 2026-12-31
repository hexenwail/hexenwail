#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# No tracked source is ever mutated. A custom command after -- runs from
# the private crate and can build ../src/render_frame.rs against other callers.
# It must return 0 on success, 1 on a mismatch, anything else on build error.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src" "$work/render_frame/tests"
cd "$work/render_frame"
source_file=../src/render_frame.rs
original=$here/../../src/render_frame.rs
cp "$original" "$source_file"
cp "$here/../../src/cl_visible.rs" ../src/

replay() {
    cargo test --release --offline --no-run || return 2
    local status=0
    cargo test --release --offline > "$work/test.log" 2>&1 || status=$?
    cat "$work/test.log"
    if ((status == 0)); then return 0; fi
    if ((status == 101)) && grep -q '^test result: FAILED' "$work/test.log"; then return 1; fi
    return 2
}
if [[ ${1:-} == -- && $# -gt 1 ]]; then
    shift
    check=("$@")
elif (($# == 0)); then
    cp "$here/../Cargo.toml" .
    cp "$here"/*.rs "$here"/*.txt tests/
    export CARGO_TARGET_DIR=$work/target
    check=(replay)
else
    echo 'usage: mutants.sh [-- command ...]' >&2
    exit 2
fi
"${check[@]}" > "$work/check.log" 2>&1 || { cat "$work/check.log" >&2; exit 2; }

# name | literal production expression | replacement (one match required)
mutants=(
    'viewport|left -= (left > 0)|left -= (left > 1_000)'
    'far-plane|4096.0, 262144.0|4096.0, 65536.0'
    'deform|submerged == 0|submerged != 0'
    'reflection-axis|if horizontal != 0|if horizontal == 0'
    'viewer|chase == 0 && model != 0|chase != 0 && model != 0'
    'mirror-depth|reflection == (self.reversed|reflection != (self.reversed'
    'water-alpha|v.alpha.clamp(0.1, 1.0)|v.alpha.clamp(0.2, 1.0)'
    'profile|let profile = v.speeds >= 2|let profile = v.speeds > 2'
    'stencil|if v.stencil != 0|if v.stencil == 0'
    'water-stash|BeginWater if v.result == 0 => Unstash|BeginWater if v.result == 0 => Opaque'
    'refraction|WantRefract if v.result != 0|WantRefract if v.result == 0'
    'liquid-order|v.trans_water = v.empty;|v.trans_water = 1 - v.empty;'
    'oit-repeat|NextPass if v.result != 0 => Particles|NextPass if v.result != 0 => EndOit'
    'mirror-restoration|MirrorWorld => MirrorGrid|MirrorWorld => MirrorTexture'
    'shadow-budget|Grid if reflected == 0|Grid if reflected != 0'
    'water-ssao|Entities if water == 0|Entities if water != 0'
    'hunk-alignment|f.hunk & 3|f.hunk & 2'
    'null-world|LowPrecision if f.world == 0|LowPrecision if f.world != 0'
    'translucent-edges|f.translucent != 0 && f.allow != 0|f.translucent != 0'
    'soft-timing|if !timing => SoundBefore|if timing => SoundBefore'
    'ambient|s.ambient.max(0)|s.ambient.max(1)'
    'warp-rect|w = self.max_width as f32;|w = self.max_width as f32 - 1.0;'
    'warp-switch|s.warp != warp|s.warp == warp'
    'timeout|realtime - since > 25.0|realtime - since >= 25.0'
    'loading-grace|now - start < 0.5|now - start <= 0.5'
    'loading-cadence|now < next|now <= next'
    'loading-average|0.5 * (old + elapsed)|0.25 * (old + elapsed)'
    'loading-share|cost / 0.05|cost / 0.1'
    'loading-cap|clamp(0.1, 2.0)|clamp(0.1, 3.0)'
    'software-skip|(!gl && s.skip != 0)|(gl && s.skip != 0)'
    'page-turn|if full >= s.pages|if full > s.pages'
    'intermission|Quake if s.result == 0|Quake if s.result != 0'
    'postprocess|s.gles == 0 && s.result == 0|s.gles == 0 && s.result != 0'
    'hud|Hud if s.result == 0|Hud if s.result != 0'
    'readouts|Readouts if s.fields != 0|Readouts if s.fields == 0'
    'screenshot|EndPost if s.shot != 0|EndPost if s.shot == 0 && s.gles != 0'
    'warmup|if s.startup == 0 && s.skip == 0|if s.startup != 0 && s.skip == 0'
    'presentation|Palette if s.copy_top != 0|Palette if s.copy_top == 0'
)
survived=0
for mutation in "${mutants[@]}"; do
    IFS='|' read -r name from to <<< "$mutation"
    FROM="$from" TO="$to" perl -0pe '
        die "expected one match\n" unless s/\Q$ENV{FROM}\E/$ENV{TO}/g == 1;
    ' "$original" > "$source_file"
    status=0
    "${check[@]}" > "$work/check.log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED $name"; survived=$((survived + 1)) ;;
        1) echo "killed $name" ;;
        *) echo "broken mutant: $name" >&2; cat "$work/check.log" >&2; exit 2 ;;
    esac
done
((survived == 0)) || exit 1
echo "PASS: all ${#mutants[@]} mutants killed"
