#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Custom command after -- runs in the isolated engine crate. Only a run-time
# mismatch may exit 1; report compilation/link or infrastructure errors as 2.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ulimit -c 0
mkdir -p "$work/rust/src"
cd "$work/rust"
ln -s "$here/../../../hexenworld" ../hexenworld
ln -s "$here/../../"{hashindex,mathlib} .
cp "$here/../../"{Cargo.toml,build.rs} .
ln -s "$here/../../src/"*.rs src/
rm src/{cl_entities,cl_clock,brush_types}.rs
cp "$here/../../src/"{cl_entities,cl_clock,brush_types}.rs src/
export CARGO_TARGET_DIR=$work/target

replay() {
    local status=0 renderer
    cargo test --offline --release --manifest-path cl_entities/Cargo.toml --no-run || return 2
    cargo build --offline --release --features cl_entities,cl_entities_hw,hashindex,strlcpy,mathlib || return 2
    for renderer in gl gles software; do
        cc "$work/$renderer.o" "$CARGO_TARGET_DIR/release/libengine_rs.a" \
            -Wl,--gc-sections -lm -o "$work/$renderer" || return 2
    done
    cargo test --offline --release --manifest-path cl_entities/Cargo.toml > "$work/test.log" 2>&1 || status=$?
    cat "$work/test.log"
    if ((status != 0)); then
        if ((status == 101)) && grep -q '^test result: FAILED' "$work/test.log"; then return 1; fi
        return 2
    fi
    for renderer in gl gles software; do
        "$work/$renderer" > "$work/run" || return 1
        diff -u "$here/fixtures/$renderer.txt" "$work/run" || return $?
    done
}

if [[ ${1:-} == -- && $# -gt 1 ]]; then
    shift
    check=("$@")
elif (($# == 0)); then
    mkdir -p cl_entities/tests
    cp "$here/../"{Cargo.toml,build.rs} cl_entities/
    mkdir -p tests
    cp "$here/../../tests/shared_abi.rs" tests/
    cp -r "$here/replay.rs" "$here/fixtures" "$here/wire" cl_entities/tests/
    (
        cd "$here/../../../.."
        source engine/rust/cl_entities/tests/targets.sh
        build_adapters "$work"
    )
    check=(replay)
else
    echo 'usage: mutants.sh [-- command ...]' >&2
    exit 2
fi
"${check[@]}" > "$work/check.log" 2>&1 || { cat "$work/check.log" >&2; exit 2; }

mutants=(
    'static-count@count as usize * stride@0 * stride'
    'pool-sentinel@*reference = 199;@*reference = 99;'
    'repeat-view@*count = state.count;@*count = state.count + 1;'
    'tick-cap@times[0] - MAX_TICK@times[0] - 0.2'
    'extrapolation@frac.clamp(0.0, 2.0)@frac.clamp(0.0, 1.0)'
    'wrap-angle@crate::angles::half_turn(d)@if d > 180.0 { d - 180.0 } else { crate::angles::half_turn(d) }'
    'step-finish@(now - start) / (finish - start)@1.0'
    'step-reset@*self.flags() &= !RESETMOVE;@*self.flags() |= RESETMOVE;'
    'teleport@.abs() > 100.0@.abs() > 101.0'
    'viewer-clamp@viewer && frame.fraction > 1.0@viewer && frame.fraction > 2.0'
    'baseline@*ent.baseline() & 1 == 0@*ent.baseline() & 1 != 0'
    'efrag@!= 0 { return 1; } // remove@!= 0 { continue; } // remove'
    'decay@dl.radius += frame * dl.decay;@dl.radius -= frame * dl.decay;'
    'near-band@distance(org, self.eye) > 600.0@distance(org, self.eye) > 1000.0'
    'far-band@far < 1200.0@far < 10.0'
    'style@* 22@* 23'
    'profile-jitter@p.jitter != 0@p.jitter == 0'
    'muzzle-reject@if applied == 0@if applied == 2'
    'quake@effects & (DARK | FIELD)@effects & DARK'
    'held-flash@*ent.flags() & FLASH_HELD@*ent.flags() & 0'
    'trail-priority@(2, 2), (5, 4)@(2, 4), (5, 2)'
    'no-light@if pimp & NO_LIGHT == 0@if pimp & NO_LIGHT != 0'
    'missile-skip@random() & 3 == 0@random() & 3 != 0'
    'trail-light@radius - random() % 20@radius + random() % 20'
    'publish-alpha@if alpha == 1@if alpha == 2'
    'self-light@if msgtime == 0.0@if msgtime != 0.0'
    'truncate@bytes.len().min(64 - 1)@bytes.len().min(64 - 2)'
    'sprite-cache@*slot.kind() == SPRITE@*slot.kind() != SPRITE'
    'soft-placeholder@*slot.placeholder() = 0;@*slot.placeholder() = 1;'
    'overflow@else { return -2; }@else { return -1; }'
    'map-purge@flush != 0 && purge != 0@flush != 0 || purge != 0'
    'hunk-cache@if m.on_hunk() { Clear::FreeHunk }@if !m.on_hunk() { Clear::FreeHunk }'
    'cache-failure@=> Cache::Failed,@=> Cache::Return,'
    'stream-flags@=> Cache::LoadKeepFlags,@=> Cache::Load,'
    'restore-glow@*m.glow() = *m.orig_glow();@*m.glow() = [0.0; 10];'
    'reupload@& 0xd000@& 0'
)
survived=0
for mutation in "${mutants[@]}"; do
    IFS=@ read -r name from to <<< "$mutation"
    case "$name" in
        tick-cap|extrapolation) source_file=cl_clock.rs ;;
        style) source_file=brush_types.rs ;;
        *) source_file=cl_entities.rs ;;
    esac
    original=$here/../../src/$source_file
    FROM="$from" TO="$to" perl -0pe '
        die "expected one match\n" unless s/\Q$ENV{FROM}\E/$ENV{TO}/g == 1;
    ' "$original" > "src/$source_file"
    status=0
    "${check[@]}" > "$work/check.log" 2>&1 || status=$?
    cp "$original" "src/$source_file"
    case $status in
        0) echo "SURVIVED $name"; survived=$((survived + 1)) ;;
        1) echo "killed $name" ;;
        *) echo "broken mutant: $name" >&2; cat "$work/check.log" >&2; exit 2 ;;
    esac
done
((survived == 0)) || exit 1
echo "PASS: all ${#mutants[@]} mutants killed"
