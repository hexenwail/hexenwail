#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Each probe changes a single production expression in a private crate.
set -euo pipefail
cd "$(dirname "$0")/../../../../.."
root=$PWD/engine/rust
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust"
crate=$work/engine/rust
cp -r "$root"/{Cargo.toml,build.rs,src} "$crate/"
ln -s "$root"/{mathlib,hashindex} "$crate/"
ln -s "$root"/../hexenworld "$work/engine/"
export PACKETS_ONLY=1
export RUST_LIB=$crate/target/release/libengine_rs.a
run() {
    cargo build --quiet --release --offline --manifest-path "$crate/Cargo.toml" --features sv_main_sound
    OUT=$work/run bash "$root/sv_main/sound/tests/replay.sh" >"$work/log" 2>&1
}
mutant() {
    local file=src/${3:-sv_main_sound}.rs
    sed "$2" "$root/$file" >"$crate/$file"
    if cmp -s "$root/$file" "$crate/$file"; then echo "empty: $1"; exit 2; fi
    cargo build --quiet --release --offline --manifest-path "$crate/Cargo.toml" --features sv_main_sound
    if OUT=$work/run bash "$root/sv_main/sound/tests/replay.sh" >"$work/log" 2>&1; then
        echo "survived: $1"; exit 1
    fi
    if ! grep -Eq '^test (frozen_packets|entity_channel_width) .*FAILED$' "$work/log"; then tail -16 "$work/log"; exit 2; fi
    cp "$root/$file" "$crate/$file"
    echo "killed: $1"
}
run || { tail -18 "$work/log"; exit 2; }
mutant room 's/cursize > MAX_DATAGRAM/cursize >= MAX_DATAGRAM/'
mutant packed 's/ent >= SND_MAX_PACKED_ENTITY/ent > SND_MAX_PACKED_ENTITY/'
mutant stop 's/=> SVC_STOPSOUND_LARGE/=> SVC_STOPSOUND/'
mutant position 's/=> SVC_SOUND_UPDATE_POS_LARGE/=> SVC_SOUND_UPDATE_POS/'
mutant large-channel 's/MSG_WriteByte(msg, channel);/MSG_WriteByte(msg, ent);/' sv_event_wire
mutant attenuation 's/units: 64.0/units: 63.0/' lib
mutant high 's/const SND_OVERFLOW2: i32 = 1 << 3/const SND_OVERFLOW2: i32 = 1 << 2/' lib
mutant low 's/const SND_OVERFLOW: i32 = 1 << 2/const SND_OVERFLOW: i32 = 0/' lib
mutant volume 's/flags |= self.volume;/flags |= self.attenuation;/' lib
mutant precache-zero 's/1\.\.MAX_SOUNDS as c_int/0..MAX_SOUNDS as c_int/'
mutant precache-warning 's/%s: %s not precached/%s: %s missing/' sv_precache_index
mutant direction-room 's/h2_room: 16/h2_room: 15/' lib
mutant bounds-room 's/h2_room: 36/h2_room: 35/' lib
mutant box-room 's/h2_room: 15/h2_room: 14/' lib
mutant radius-room 's/h2_room: 13/h2_room: 12/' lib
mutant direction-scale 's/DIRECTION_UNITS: f32 = 16.0/DIRECTION_UNITS: f32 = 15.0/' lib
mutant box 's/\[dmin, dmax\]/[dmax, dmin]/' sv_event_wire
mutant particle '/MSG_WriteByte(msg, count);/{s/count/color/;n;s/color/count/;}' sv_event_wire
