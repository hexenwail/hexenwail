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
    local file=src/sv_main_sound.rs
    sed "$2" "$root/$file" >"$crate/$file"
    if cmp -s "$root/$file" "$crate/$file"; then echo "empty: $1"; exit 2; fi
    cargo build --quiet --release --offline --manifest-path "$crate/Cargo.toml" --features sv_main_sound
    if OUT=$work/run bash "$root/sv_main/sound/tests/replay.sh" >"$work/log" 2>&1; then
        echo "survived: $1"; exit 1
    fi
    if ! grep -Eq '^test (frozen_packets|entity_channel_width) .*FAILED$' "$work/log"; then tail -16 "$work/log"; exit 2; fi
    echo "killed: $1"
}
run || { tail -18 "$work/log"; exit 2; }
mutant room 's/cursize > MAX_DATAGRAM/cursize >= MAX_DATAGRAM/'
mutant packed 's/ent >= sf().snd_max_packed_entity/ent > sf().snd_max_packed_entity/'
mutant stop 's/sf().msg_stopsound_large/sf().msg_stopsound/'
mutant position 's/sf().msg_sound_update_pos_large/sf().msg_sound_update_pos/'
mutant attenuation 's/attenuation, 64.0/attenuation, 63.0/'
mutant high 's/field_mask |= f.snd_overflow2;/field_mask |= f.snd_overflow;/'
mutant low 's/if sound_num >= MAX_SOUNDS_OLD/if sound_num > MAX_SOUNDS_OLD/'
mutant volume 's/field_mask |= f.snd_volume;/field_mask |= f.snd_attenuation;/'
mutant box 's/\[dmin, dmax\]/[dmax, dmin]/'
mutant particle 's/org, dir, color, count);/org, dir, count, color);/'
