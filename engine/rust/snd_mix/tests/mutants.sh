#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src" "$work/snd_mix" "$work/tests"
cp "$here/../../tests/"{shared_abi,replay_build}.rs "$work/tests/"
cp -r "$here/.."/{Cargo.toml,tests} "$work/snd_mix/"
cp "$here/../../src/"{lib,snd_types}.rs "$work/src/"
cd "$work"
run=(cargo test --release --offline --manifest-path snd_mix/Cargo.toml)
source=$here/../../src/snd_mix.rs
variant() {
    sed "$1" "$source" >src/snd_mix.rs
    if cmp -s "$source" src/snd_mix.rs; then echo "mutation didn't apply" >&2; exit 2; fi
    "${run[@]}" --no-run --quiet
}
variant 's/target_feature = "sse2"/any()/g'
"${run[@]}"
mutant() {
    variant "$2"
    if "${run[@]}" >log 2>&1 || ! grep -q '^test replay_dma .* FAILED$' log; then
        cat log >&2; echo "FAIL: $1 survived or crashed" >&2; exit 1
    fi
    echo "killed: $1"
}
mutant drop-last 's/for k in 2\.\.N {/for k in 2..N.saturating_sub(1) {/'
mutant clamp 's/\.clamp(-32768, 32767)//'
mutant stereo 's/ch.extravol\[\.\.extra\].iter().any/ch.extravol.iter().any/'
mutant stale 's/self.extra\[\.\.n\].fill(\[0; SND_EXTRA_CHANNELS\]);/ /'
mutant filter 's/for frame in \&mut self.extra\[\.\.n\]/for frame in \&mut self.extra[..0]/'
mutant volume 's/let g = scale(vol);/let g = vol;/'
mutant cursor 's/for (out, \&sample) in self.extra.iter_mut().zip(src)/for (out, \&sample) in self.extra.iter_mut().zip(\&src[1..])/'
