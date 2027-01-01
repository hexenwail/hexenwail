#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Optional -- COMMAND runs in a private engine/rust with its own archive sources.
# COMMAND must return 1 for a failed assertion, 2 for a build failure.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/engine/rust/src" "$work/original"
cp src/{cl_predict_hw,msg_io,physent}.rs "$work/original/"
replay() {
    cargo test --offline --release --manifest-path cl_predict_hw/Cargo.toml --no-run || return 2
    local bins=("$CARGO_TARGET_DIR"/release/deps/cl_predict_hw_rs-*)
    local bin
    for bin in "${bins[@]}"; do
        [[ -x $bin ]] || continue
        timeout 30 "$bin" || return 1
        return 0
    done
    return 2
}
if [[ ${1:-} == -- ]]; then
    shift
    mkdir -p "$work/engine/hexenworld/shared"
    cp ../hexenworld/shared/hufffreq.h "$work/engine/hexenworld/shared/"
    cp -R Cargo.toml build.rs src "$work/engine/rust/"
    kill_cmd=("$@")
else
    dest=$work/engine/rust/cl_predict_hw
    mkdir -p "$dest/tests"
    cp -R cl_predict_hw/{Cargo.toml,src} "$dest/"
    cp -R cl_predict_hw/tests/{fixtures,replay.rs} "$dest/tests/"
    cp src/{lib,cl_predict_hw,msg_io,physent,sizebuf}.rs "$work/engine/rust/src/"
    mkdir -p "$work/engine/rust"/{msg_io,tests}
    cp msg_io/build.rs "$work/engine/rust/msg_io/"
    cp tests/shared_abi.rs "$work/engine/rust/tests/"
    kill_cmd=(replay)
fi
cd "$work/engine/rust"
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }

# Literal matches: a stale or ambiguous source anchor is a broken mutant.
survived=0
count=0
while IFS='|' read -r name before after; do
    cp "$work/original/"*.rs src/
    BEFORE=$before AFTER=$after perl -0pi -e '
        $matches += s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g;
        END { die "mutant anchor not unique\n" unless $matches == 1 }
    ' src/{cl_predict_hw,msg_io,physent}.rs
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|prediction frame' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
frame ceiling|clamp(1, 255)|clamp(1, 254)
move low bound|move_distance(i8::MIN.into())|move_distance(-127)
negative half angle|else { -0.5 }|else { 0.5 }
angle sign extension|angle16(angle) as i16|angle16(angle) as u16
impulse mask|self.impulse & 255|self.impulse & 127
ack inclusive|.sequence <= ack)|.sequence < ack)
reuse stale prediction|slot.predicted = 0;|slot.predicted = 1;
record clears choke|self.choked = 0;|self.choked = 1;
missing ack seed|self.ack_state.oldbuttons = oldbuttons;|self.ack_state.oldbuttons = 0;
ack latches every button|last.cmd.buttons & BUTTON_JUMP|last.cmd.buttons
settle newer|sub(entry.after.origin, self.error)|sub(entry.after.origin, self.error.map(core::ops::Neg::neg))
settle last|last.after.velocity = velocity;|last.after.velocity = origin;
error streak|self.bad_streak >= 3|self.bad_streak >= 2
respawn snap|if respawned|if !respawned
correction decay|exp(-dt / tau)|exp(-dt * tau)
stale ack|ack < p.ack|ack > p.ack
split boundary|while msec > 50|while msec >= 50
split impulse|self.cmd.impulse = 0;|self.cmd.impulse = 1;
partial impulse|            cmd.impulse = 0;|            cmd.impulse = 3;
choke hold|if p.choked == 0|if p.choked != 0
invisible invalidation|result.valid = 0;|result.valid = 1;
overrun fallback|self.overflowed != 0|self.overflowed == 0
drawn offset|add(replay.state.origin, p.offset)|sub(replay.state.origin, p.offset)
collision reach|COLLISION_REACH: f32 = 256.0|COLLISION_REACH: f32 = 255.0
reach margin|COLLISION_REACH + msec as f32|COLLISION_REACH
stable ties|ranks[pos - 1].0 > distance|ranks[pos - 1].0 >= distance
selection ceiling|const MAX_SOLIDS: usize = 256|const MAX_SOLIDS: usize = 255
rotated brush|self.bounds([-radius; 3], [radius; 3]);|self.bounds(mins, maxs);
corpse filter|flags & PF_DEAD|flags & PF_CROUCH
crouch bounds|flags & PF_CROUCH|flags & PF_DEAD
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
