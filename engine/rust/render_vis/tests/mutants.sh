#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay, or -- COMMAND in a private engine/rust copy.
# Custom commands return 1 for a behavioral mismatch, 2 for build errors.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/src" "$work/render_vis/tests" "$work/tests"
cp tests/{shared_abi,replay_build}.rs "$work/tests/"
cp src/{lib,brush_types,cl_visible,render_vis}.rs "$work/src/"
if [[ ${1:-} == -- ]]; then
    shift
    cmd=("$@")
else
    cp render_vis/Cargo.toml "$work/render_vis/"
    cp -r render_vis/tests/{replay.rs,fixtures} "$work/render_vis/tests/"
    cmd=(replay)
fi

replay() {
    local args=(--release --offline --manifest-path render_vis/Cargo.toml)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" --no-fail-fast && return 0
    grep -q 'test result: FAILED' "$work/log" || return 2
    return 1
}

# One literal replacement, checked for uniqueness. No build or timing failure
# can stand in for a failed assertion.
mutants=(
    'efrag upper bound|1..=count {~1..count {'
    'reflection reuse|mirror != 0 || water != 0 || (~mirror != 0 || ('
    'novis cache reuse|(all || old == eye)~(old == eye)'
    'negative novis|let all = novis != 0;~let all = novis > 0;'
    'PVS leaf bias|bits.trailing_zeros() as usize + 1~bits.trailing_zeros() as usize'
    'PVS partial byte|crate::pvs::row_bytes(available)~available / 8'
    'ancestor marks|node = (*node).parent;~node = ptr::null_mut();'
    'shader bit bias|1 << (i & 31)~1 << ((i - 1) & 31)'
    'mask cache eye|cache.origin = *eye;~cache.origin = [0.0; 3];'
    'mask sky|oldsky == 0 && leaf.contents == SKY~leaf.contents == SKY'
    'mirror world pass|mirror_index >= 0~mirror_index > 0'
    'ninety degree planes|if x == 90.0~if x == 91.0'
    'contact cull|corner(p.signbits) < p.dist~corner(p.signbits) <= p.dist'
    'screen slopes|-1.0 / (x * width)~1.0 / (x * width)'
    'clip transform|dot([-x, y, z],~dot([x, y, z],'
    'corner indexes|normal[axis] < 0.0~normal[axis] > 0.0'
    'rotated brush|d <= -(radius as f64)~d <= radius as f64'
    'splitter|if sides == 3 { return node; }~if sides == 3 { return ptr::null_mut(); }'
    'entity dedup|seen != self.frame && self.capacity~self.capacity'
    'entity capacity|self.visible, self.capacity as usize~self.visible, self.capacity as usize - 1'
    'bad entity|*bad = kind;~*bad = -1;'
    'sky surfaces|self.oldsky != 0~self.oldsky == 0'
    'far clip|beyond(bounds, eye, clip_sq)~false'
    'liquid faces|UNDERWATER | DRAWTURB~UNDERWATER'
    'mirror chains|gl.mirror == 0 || texture !=~gl.mirror >= 0 || texture !='
    'lightmap status|Err(Error::Lightmap) => 2~Err(Error::Lightmap) => 0'
    'backface epsilon|EPSILON: f64 = 0.01~EPSILON: f64 = 0.0'
    'multiplayer draw|clients > 1~clients > 2'
    'node key|renderer.advance(ptr::null_mut());~/* omit node key */'
    'coplanar order|(!(d >= 0.0)) as usize~(!(d > 0.0)) as usize'
)

src=$PWD/src/render_vis.rs
cd "$work"
"${cmd[@]}" >log 2>&1 || { cat log >&2; echo 'baseline failed' >&2; exit 2; }
survived=0
for mutant in "${mutants[@]}"; do
    name=${mutant%%|*}
    edit=${mutant#*|}
    OLD=${edit%%~*} NEW=${edit#*~} perl -0pe '
        s/\Q$ENV{OLD}\E/$ENV{NEW}/g == 1 or die "expected one source match: $ENV{OLD}\n";
    ' "$src" >src/render_vis.rs || exit 2
    rc=0
    "${cmd[@]}" >log 2>&1 || rc=$?
    case $rc in
        0) echo "SURVIVED: $name"; ((++survived)) ;;
        1) echo "killed: $name" ;;
        *) cat log >&2; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
done
(( survived == 0 )) || exit 1
echo "PASS: all ${#mutants[@]} visibility mutants killed"
