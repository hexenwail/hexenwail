#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Use -- COMMAND to run an already-built alternate harness in the private tree.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rust=$root/engine/rust
src=$rust/src
mkdir -p "$work/engine/rust/src" "$work/engine/rust/snd_playback"
cd "$work"
ln -s "$root/common" .
ln -s "$root/engine/"{hexen2,h2shared,hexenworld} engine/
ln -s "$rust"/{Cargo.toml,build.rs,hashindex,snd_playback_target.c,*.h} engine/rust/
# Cargo builds engine-rs through the replay's parent path dependency.
# Only the mutation targets need private writable copies.
for source in "$src"/*; do
    case ${source##*/} in
        snd_playback.rs|snd_playback) cp -R "$source" engine/rust/src/ ;;
        *) ln -s "$source" engine/rust/src/ ;;
    esac
done
cp -r "$here/../"{Cargo.toml,build.rs,tests} engine/rust/snd_playback/
run=(cargo test --release --offline --quiet --manifest-path engine/rust/snd_playback/Cargo.toml)
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
fi
compile() {
    if ! "${run[@]}" --no-run >build.log 2>&1; then
        cat build.log >&2
        exit 2
    fi
}
compile
"${run[@]}"
count=0
survived=0
mutant() {
    local file=$1 name=$2
    sed "$3" "$src/$file" > "engine/rust/src/$file"
    if cmp -s "$src/$file" "engine/rust/src/$file"; then
        echo "mutation didn't apply: $name" >&2
        exit 2
    fi
    compile
    if "${run[@]}" >run.log 2>&1; then
        echo "survived: $name" >&2
        survived=$((survived + 1))
    elif grep -Eq '(^test .*FAILED|test result: FAILED|differ: byte|Assertion .* failed)' run.log; then
        echo "killed: $name"
        count=$((count + 1))
    else
        cat run.log >&2
        exit 2
    fi
    cp "$src/$file" "engine/rust/src/$file"
}
audio() { mutant snd_playback.rs "$@"; }
music() { mutant snd_playback/music.rs "$@"; }
audio driver-choice 's/if (\*driver).preferred != 0/if (*driver).preferred == 0/'
audio rate-suffix 's/if \*end == 0 \&\& /if /'
audio mono-override 's/options.channels = 1;/options.channels = 2;/'
audio layout 's/c"stereo"/c"mono"/'
audio player-protection 's/entity != view \&\& //'
audio distance 's/attenuation == 4.0/attenuation == 3.0/'
audio duplicate 's/rand() % limit/0/'
audio move 's/ch.origin = \*origin;/ch.origin = [0.0; 3];/'
audio stop 's/if slot != 0 { return; }/return;/'
audio static-reservation 's/if loopstart == -1/if loopstart == 0/'
audio ambient-fade 's/elapsed \* fade/elapsed * 2.0 * fade/'
audio underwater 's/CONTENTS_WATER | CONTENTS_SLIME | CONTENTS_LAVA/CONTENTS_WATER/'
audio pan 's/(-90, 6)/(-90, 7)/'
audio combine 's/dst.leftvol.wrapping_add/dst.leftvol.wrapping_sub/'
audio diagnostics 's/if show == 0/if show != 0/'
audio clear 's/{ 128 } else { 0 }/{ 127 } else { 0 }/'
audio clock 's/clock.buffers += 1/clock.buffers += 2/'
audio block 's/(\*depth == 1)/(*depth == 2)/'
audio double-block 's/(\*depth == 1)/(*depth != 0)/'
audio gain 's/256.0 \* volume/255.0 * volume/'
audio stereo 's/sample(\&src\[N - 1\])/sample(\&src[0])/'
audio resample 's/let src = (i as f32 \* scale)/let src = (i as f32 * scale + 0.5)/'
music priority 's/id > s.priority/id < s.priority/'
music campaign 's/self.portal != 0/self.portal == 0/'
music remap 's/quake == 0 \&\& remapped/quake != 0 \&\& remapped/'
music map-order 's/let named_first = m.mode == MIDI/let named_first = m.mode == CD/'
music startup 's/if \*state != PENDING/if *state == PENDING/'
music toggle 's/(current == 0) as i32/(current != 0) as i32/'
music pause 's/1 if status == STREAM_PLAY/1 if status == STREAM_PAUSE/'
music rewind 's/if f.rewound != 0/if f.rewound == 0/'
music read-error 's/return READ_ERROR;/return SEEK_ERROR;/'
music midi-volume 's/{ f.midi } else/{ f.music } else/'
echo "snd_playback: $count mutants killed, $survived survived"
(( survived == 0 ))
