#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# -- COMMAND runs the former live check in a private engine/rust tree.
# Return 1 on behavioral failure, 2 on a build or setup failure.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/engine/rust"
cp -R src "$work/engine/rust/"
cp src/cl_demo.rs "$work/original"
ln -s "$PWD/hashindex" "$work/engine/rust/hashindex"
replay() {
    cargo test --offline --release --manifest-path cl_demo/Cargo.toml --no-run || return 2
    local bin name
    for name in cl_demo_rs web; do
        for bin in "$CARGO_TARGET_DIR"/release/deps/"$name"-*; do
            [[ -x $bin ]] || continue
            timeout 30 "$bin" || return 1
            break
        done
        [[ -x $bin ]] || return 2
    done
}
if [[ ${1:-} == -- ]]; then
    shift
    cp Cargo.toml build.rs "$work/engine/rust/"
    ln -s "$PWD/../hexenworld" "$work/engine/hexenworld"
    kill_cmd=("$@")
else
    for dir in hexen2 h2shared; do ln -s "$PWD/../$dir" "$work/engine/$dir"; done
    ln -s "$PWD/../../common" "$work/common"
    mkdir "$work/engine/rust/"{cl_demo,tests}
    cp tests/shared_abi.rs "$work/engine/rust/tests/"
    cp -R cl_demo/{Cargo.toml,build.rs,src,tests} "$work/engine/rust/cl_demo/"
    kill_cmd=(replay)
fi
cd "$work/engine/rust"
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }
survived=0
count=0
while IFS='@' read -r name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$work/original" >src/cl_demo.rs
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|Assertion|divergence' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
clock equality@self.time <= self.mtime@self.time < self.mtime
timedemo duplicate@self.frame == self.last_frame@self.frame != self.last_frame
slow motion@c.speed *= 0.25@c.speed *= 0.5
left arrow@-5.0 * scale@5.0 * scale
keepalive@*net_message.data == SVC_NOP@*net_message.data != SVC_NOP
record unreliable@result != 1 && result != 2@result != 1
view history@views[1] = views[0];@views[1] = [0.0; 3];
zero length@0..=limit@1..=limit
negative length@0..=limit@-1..=limit
maximum length@0..=limit@0..limit
header byte order@len.to_le_bytes()@len.to_be_bytes()
angle encoding@angle.to_le_bytes()@angle.to_be_bytes()
EOF counter@MESSAGES.wrapping_add(1)@MESSAGES.wrapping_add(2)
track sign@if negative { track.wrapping_neg()@if !negative { track.wrapping_neg()
path capacity@name.len() + extension >= PATH_MAX@name.len() + extension > PATH_MAX
intro selection@name.eq_ignore_ascii_case(b"t9")@name == b"t9"
record traversal@crate::path_checks::invalid_dots(name)@name.starts_with(b".")
interval equality@mtime < h.keys@mtime <= h.keys
thinning interval@self.interval *= 2.0@self.interval *= 1.0
key offset@offset: key.offset,@offset: key.offset + 1,
exact seek@k.time <= target@k.time < target
backstop@target = first.time;@target = 0.0;
seek mute@snd_mute_starts += 1;@snd_mute_starts += 2;
seek particles@        R_ClearParticles();@
decoded byte count@Some(size - raw.len())@Some(size - raw.len() + 1)
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
