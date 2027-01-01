#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# -- COMMAND runs the former gate in a private tree; 1 means behavioral
# failure, 2 means a broken build or harness. Never edit the live checkout.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ulimit -c 0
export CARGO_TARGET_DIR="$work/target"
port=engine/rust/cl_content
mkdir -p "$work/$port"
cp -R engine/rust/{Cargo.toml,build.rs,src} "$work/engine/rust/"
mkdir "$work/engine/rust/tests"
cp engine/rust/tests/shared_abi.rs "$work/engine/rust/tests/"
cp -R "$port/tests" "$work/$port/"
ln -s "$root/common" "$work/common"
for dir in h2shared hexen2 hexenworld; do ln -s "$root/engine/$dir" "$work/engine/$dir"; done
replay() {
    cargo test --offline --release --manifest-path "$port/Cargo.toml" --no-run || return 2
    local bin
    for bin in "$CARGO_TARGET_DIR"/release/deps/replay-*; do
        [[ -x $bin ]] || continue
        timeout 30 "$bin" || return 1
        return 0
    done
    return 2
}
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp "$port"/{Cargo.toml,build.rs} "$work/$port/"
    run=(replay)
fi
cd "$work"
"${run[@]}" >log 2>&1 || { cat log; exit 2; }
count=0
survived=0
while IFS='@' read -r component name before after; do
    file=engine/rust/src/cl_content
    if [[ $component != core ]]; then file+=/$component; fi
    file+=.rs
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$root/$file" >"$file"
    status=0
    "${run[@]}" >log 2>&1 || status=$?
    cp "$root/$file" "$file"
    case $status in
        0) echo "SURVIVED: $component $name"; survived=$((survived+1)) ;;
        1) echo "killed: $component $name ($(grep -m1 -E 'panicked at|Assertion|case [0-9]|differ' log | cut -c1-150 || true))" ;;
        *) cat log; echo "BROKEN: $component $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
core@cache hit@Cache if ok != 0 => Present@Cache if ok != 0 => Read
core@placeholder warning@Precache if ok == 0 && load.placeholder == 0 => Warn@Precache if ok == 0 && load.placeholder == 0 => Absent
core@sidecar equality@load.candidate_id >= load.path_id@load.candidate_id > load.path_id
core@old text effects@(load.old_dirs | load.dirs) & 2@load.dirs & 2
core@stream restart@pending != 0 && stream != 0@pending != 0 || stream != 0
core@rest padding@lo[i] -= 10.0;@lo[i] -= 9.0;
core@sprite numbering@self.slot * 100 + self.member@self.slot * 10 + self.member
core@interval zero@if *t <= 0.0@if *t < 0.0
alias@scale factor@1.0 / 11.0@1.0 / 10.0
alias@software ST shift@{ 16 } else { 0 }@{ 15 } else { 0 }
alias@Raven ST index@i32::from(*index) >= limit@i32::from(*index) > limit
alias@GL pose budget@MAX_FRAMES - self.reader.poses@MAX_FRAMES
alias@pose name@frame.name[..15].copy_from_slice(&name[..15])@frame.name[..14].copy_from_slice(&name[..14])
brush@plane sign bits@signbits |= 1 << axis@signbits |= 2 << axis
brush@vis case@p[..n].eq_ignore_ascii_case(name.to_bytes())@p[..n] == *name.to_bytes()
brush@ambiguous stride@if !plausible(80) && plausible(64)@if plausible(80) && plausible(64)
brush@Quake hull@j.min(1)@j.min(2)
brush@model padding@vec3(p, 0).map(|x| x - 1.0)@vec3(p, 0).map(|x| x - 2.0)
texture@count equality@n <= (len - 4) / 4@n < (len - 4) / 4
texture@palette tie@distance < best@distance <= best
texture@WAL sky@mip.sky = out.sky;@mip.sky = 0;
texture@alternate cycle@alternate: frames[1 - cycle][0]@alternate: frames[cycle][0]
texture@light minimum@v.max(8) as f32@v.max(7) as f32
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
