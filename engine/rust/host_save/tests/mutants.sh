#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run from any directory. A historical kill command following -- runs in the
# private source tree; 0 survives, 1 dies, anything else is a broken experiment.
set -euo pipefail
ulimit -c 0
root=$(cd "$(dirname "$0")/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rust=engine/rust
port=$rust/host_save
mkdir -p "$work/$port" "$work/$rust/tests"
cp "$root/$rust/tests/shared_abi.rs" "$work/$rust/tests/"
cp "$root/$port"/{Cargo.toml,build.rs} "$work/$port/"
cd "$work"

replay() {
    local tests=(cargo test --offline --release --manifest-path "$port/Cargo.toml")
    "${tests[@]}" --no-run || return 2
    if "${tests[@]}" >test.log 2>&1; then return 0; fi
    if grep -q '^test result: FAILED' test.log; then return 1; fi
    cat test.log >&2
    return 2
}
if [[ ${1-} == -- && $# -gt 1 ]]; then
    shift
    # The old gate also needed the engine archive and target-specific headers.
    ln -s "$root/common" .
    ln -s "$root"/engine/{hexen2,h2shared,hexenworld} engine/
    ln -s "$root"/$rust/{*.c,*.h,*.inc,mathlib} "$rust/"
    cp -R "$root"/$rust/{Cargo.toml,build.rs,src} "$rust/"
    cp -R "$root/$port/tests" "$port/"
    kill_cmd=("$@")
else
    mkdir -p "$rust/src" "$port/tests"
    cp "$root/$rust/src"/{host_save.rs,lib.rs} "$rust/src/"
    cp "$root/$port/tests"/{replay.rs,*.txt} "$port/tests/"
    kill_cmd=(replay)
fi

mutants=(
    'short level comment|s/text\[\.\.20\]/text[..19]/'
    'short title|s/name\.len\(\)\.min\(COMMENT\)/name.len().min(COMMENT - 1)/'
    'lose artifact tail|s/if client != 0 \{ file.integer\(sd.artifact\);/if client == 0 { file.integer(sd.artifact);/'
    'round dedicated playtime|s/file.real\(sd.time\)/file.real(sd.time as f32 as f64)/'
    'allow embedded traversal|s/\Qcrate::path_checks::invalid_dots(name)\E/name.starts_with(b".")/'
    'allow zero health|s/self.value <= 0.0/self.value < 0.0/'
    'skip save wait|s/Saving if self.answer != 0/Saving if self.answer == 0/'
    'web copy status|s/self.worker_error\(1\)/self.worker_error(3)/'
    'unrounded legacy skill|s/f64::from\(skill\) \+ 0.1/f64::from(skill)/'
    'skip zero mode|s/value >= 0.0/value > 0.0/'
    'omit artifact restore|s/Masks if client/Masks if !client/'
    'ignore archive override|s/Inspect if self.answer != 0/Inspect if self.answer == -1/'
    'write inactive client|s/clients && self.free != 0/clients \&\& self.free == -1/'
    'missing level nonfatal|s/self.mode == 2 \{ Missing/self.mode == 3 { Missing/'
    'bad token accepted|s/Token if self.answer < 0 => BadBrace/Token if self.answer < 0 => Close/'
    'accept oversized block|s/len == BLOCK - 1/len == BLOCK/'
    'skip restored marker|s/\(1\.\.=3\)/\(1..=1\)/'
    'no model correction|s/self.answer as f32 != self.value/self.answer as f32 == self.value/'
    'restart uses time delta|s/mode == 3 \{ 0.0/mode == 2 { 0.0/'
    'claim occupied page|s/id == 0 \|\| owner == index/id != 0 || owner == index/'
)
"${kill_cmd[@]}" >baseline.log 2>&1 || { cat baseline.log >&2; exit 2; }
killed=0
for mutant in "${mutants[@]}"; do
    name=${mutant%%|*}
    perl -0777 -pe "${mutant#*|} or die 'missing mutant anchor'" "$root/$rust/src/host_save.rs" > "$rust/src/host_save.rs"
    status=0
    "${kill_cmd[@]}" >mutant.log 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name" ;;
        1) echo "killed: $name"; ((++killed)) ;;
        *) echo "broken mutant: $name" >&2; cat mutant.log >&2; exit 2 ;;
    esac
done
echo "$killed/${#mutants[@]} killed"
(( killed == ${#mutants[@]} ))
