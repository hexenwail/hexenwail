#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# With -- COMMAND, pass COMMAND the same --mutant archive as test_snd_surround.py.
set -euo pipefail
ulimit -c 0
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
src=$root/engine/rust/src
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/src"
cd "$work"
ln -s "$root/"{common,oslibs} .
ln -s "$root/engine/"{hexen2,h2shared} engine/
cp -r "$src/"{lib.rs,host_args.rs,snd_types.rs,snd_playback.rs,snd_playback,platform_flags.rs,platform_audio.rs,platform_audio} engine/rust/src/
if [[ ${1:-} == -- ]]; then
    shift
    gate=("$@")
else
    mkdir engine/rust/{platform_audio,tests}
    cp "$here/../../tests/shared_abi.rs" engine/rust/tests/
    cp -r "$here/../"{Cargo.toml,build.rs,tests} engine/rust/platform_audio/
fi
check() {
    if [[ -v gate ]]; then
        rustc --edition=2021 --crate-type=staticlib -O -Cpanic=abort --cfg 'feature="snd_playback"' \
            --cfg 'feature="platform_audio"' --cfg 'feature="platform_alsa"' \
            -o audio.a engine/rust/src/lib.rs || return 2
        "${gate[@]}" --mutant "$work/audio.a"
    else
        local cargo=(cargo test --offline --release --manifest-path engine/rust/platform_audio/Cargo.toml)
        "${cargo[@]}" --no-run || return 2
        "${cargo[@]}"
    fi
}
check
killed=0
survived=0
mutant() {
    local file=$1 name=$2 result=0
    sed "$3" "$src/$file" > "engine/rust/src/$file"
    if cmp -s "$src/$file" "engine/rust/src/$file"; then
        echo "no change: $name" >&2
        exit 2
    fi
    check > run.log 2>&1 || result=$?
    if (( result == 0 )); then
        echo "survived: $name" >&2
        ((++survived))
    elif (( result != 2 )) && grep -Eq '^@@ |Assertion .* failed|^test result: FAILED' run.log; then
        echo "killed: $name ($(grep -Em1 '^@@ |Assertion .* failed|^test result: FAILED' run.log))"
        ((++killed))
    else
        cat run.log >&2
        echo "broken run: $name" >&2
        exit 2
    fi
    cp "$src/$file" "engine/rust/src/$file"
}
sdl() { mutant platform_audio.rs "$@"; }
alsa() { mutant platform_audio/alsa.rs "$@"; }
sdl whole-frames 's/frames \* channels;/frames * channels.min(2);/'
sdl failed-switch 's/print!(c"SDL audio: device has %d channels, could not switch/spec = want; print!(c"SDL audio: device has %d channels, could not switch/'
sdl requery 's/spec = want;/if unsafe { SDL_GetAudioStreamFormat(stream, \&mut spec, null_mut()) } { spec = want; }/'
sdl rate-boundary 's/\.\.=11025 =>/..=11024 =>/'
sdl driver-name 's/c"Web Audio"/c"SDL"/'
sdl exact-end 's|position >= size|position >= size / width|'
sdl silence 's/= \[0; 6144\]/= [1; 6144]/'
sdl wrap 's/if bytes > 0 { offset = 0; }/if bytes > 0 { offset = 1; }/'
sdl signed-format 's/spec.format == S8/spec.format == U8/'
sdl rate-retry 's/request.freq != DEFAULT_SPEED/request.freq == DEFAULT_SPEED/'
sdl allocation-error 's/Failed allocating memory/Failed allocating ring/'
sdl shutdown-flags '/Shutting down SDL audio/s/CON_Printf(2,/CON_Printf(0,/'
alsa surround 's/channels = 2;/channels = requested_channels;/'
alsa required-symbol '/\[require c"snd_pcm_hw_params_get_period_size"\]/d'
alsa buffer-rounding 's/frames - base >= base >> 1/frames - base >= base/'
alsa period 's/frames \/ 4/frames \/ 2/'
alsa rate-retry '/for \&candidate/,/if set/ s/rate = requested as u32;/rate = 44100;/'
alsa format-retry 's/bits = if bits == 8 { 16 } else { 8 }/bits = if bits == 8 { 8 } else { 16 }/'
alsa alternate 's/channels = alternate;/channels = requested_channels.min(2);/'
alsa first-commit 's/(self.api.snd_pcm_mmap_commit)(self.pcm, offset, frames);/(self.api.snd_pcm_mmap_commit)(self.pcm, offset, 0);/'
alsa offset 's/offset as i32 \* channels/offset as i32/'
alsa paint-clock 's/(paintedtime - soundtime) \/ channels/paintedtime - soundtime/'
alsa prepared 's/if state == PREPARED/if false/'
alsa running 's/PREPARED | RUNNING/PREPARED/'
alsa open-leak '/ALSA: error opening device/a\        core::mem::forget(api);'
alsa mmap-error 's/self.position(descriptor)?;/let _ = self.position(descriptor);/'
echo "platform_audio: $killed killed, $survived survived"
(( survived == 0 ))
