#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Invoked by the three numbered mutation lists, never by the normal gate.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
crate=$(cd "$here/../../.." && pwd)
part=$1; shift
sel=()
while [[ $1 != -- ]]; do sel+=("$1"); shift; done
shift
mutants=("$@")
if ((${#sel[@]} == 0)); then
    for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi
if [[ -n ${WORKDIR:-} ]]; then mkdir -p "$WORKDIR"; fi
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/hw-$part.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust"
cp -R "$crate/"{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$crate/../hexenworld" "$work/hexenworld"
# Match the original mutation profile (the callback builds are gated separately).
export VM_CALLBACKS=0 OUT=$work RUST_LIB=$work/target/release/libengine_rs.a
HW_TIMEOUT=${HARNESS_TIMEOUT:-$([[ -n ${CI:-} ]] && echo 600 || echo 1200)}
export HW_PART=$part HW_PROBE=$work/$part-replay/probe HW_TIMEOUT
export HW_MUTANT_CASES=${HARNESS_CASES:-50000}
export CARGO_PROFILE_RELEASE_INCREMENTAL=true
engine=(cargo build --release --offline --manifest-path "$work/rust/Cargo.toml"
        --target-dir "$work/target" --features sv_main_hw)
replay=(cargo test --release --offline --manifest-path "$here/../Cargo.toml"
        --target-dir "$work/cargo" --test replay)
run() {
    "${replay[@]}" -- --exact replay >"$work/run.log" 2>&1 &&
        grep -Fxq 'test replay ... ok' "$work/run.log"
}
"${engine[@]}"
bash "$here/build.sh" "$part" replay
"${replay[@]}" --no-run
run || { cat "$work/run.log" >&2; echo 'FAIL: unmutated baseline' >&2; exit 2; }

killed=0 bad=0
for n in "${sel[@]}"; do
    [[ $n =~ ^[1-9][0-9]*$ && $n -le ${#mutants[@]} ]] || exit 2
    m=${mutants[n-1]}
    kind=${m%%|*}; rest=${m#*|}; name=${rest%%|*}; sub=${rest#*|}
    file=sv_main_hw.rs
    if [[ $kind == PARMS:KILL ]]; then file=lib.rs; kind=KILL; fi
    orig=$crate/src/$file
    src=$work/rust/src/$file
    perl -0pe "$sub" "$orig" >"$src"
    if cmp -s "$src" "$orig"; then
        echo "BROKEN MUTANT #$n (no change): $name" >&2
        exit 2
    fi
    if ! "${engine[@]}" >"$work/build.log" 2>&1 ||
        ! bash "$here/build.sh" "$part" relink >>"$work/build.log" 2>&1; then
        cat "$work/build.log" >&2
        echo "BROKEN MUTANT #$n (build): $name" >&2
        exit 2
    fi
    if run; then
        verdict=survived
    elif grep -q 'MISMATCH' "$work/run.log"; then
        verdict=killed
    else
        cat "$work/run.log" >&2
        echo "BROKEN MUTANT #$n (not a comparison failure): $name" >&2
        exit 2
    fi
    cp "$orig" "$src"
    case $kind:$verdict in
        KILL:killed) killed=$((killed + 1)); echo "killed #$n: $name -- $(grep -m1 MISMATCH "$work/run.log")" ;;
        EQUIVALENT:survived|CONTROL:survived) echo "$kind #$n: $name (survives)" ;;
        *) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict" ;;
    esac
done
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
((bad == 0)) || exit 1
echo PASS
