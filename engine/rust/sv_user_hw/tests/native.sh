#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Two separate executables: the C audit with only its shared dependencies,
# and a caller of the production archive with its real C layout adapters.
set -euo pipefail
port=$1 mode=$2
shift 2
rust=$(cd "$(dirname "$0")/../.." && pwd)
engine=$(cd "$rust/.." && pwd)
shared=$engine/hexenworld/shared
server=$engine/hexenworld/server
here=$rust/$port/tests
fixture=$here/fixtures/records.txt
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
flags=(-DH2W -DSERVERONLY -I"$server" -I"$shared" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -O2 -Wall -Wno-unused-function -fno-fast-math -ffp-contract=off
       -ffunction-sections -fdata-sections)
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
sources=("$here/gen_fixtures.c")
case $port in
    sv_user_hw)
        sources+=("$server/sv_user.c" "$engine/h2shared/world.c")
        original=("$here/sv_user_replay.c" "$shared/pmove.c" "$shared/pmovetst.c")
        dependencies=mathlib,link_ops
        adapters=("$rust/"{sv_user_hw,pmove,pmovetst,world,phys}_target.c)
        property=subdivision ;;
    sv_multicast_hw)
        # original.c strips c_ from __func__ in diagnostics.
        original=("$here/original.c")
        dependencies=msg_io,sizebuf
        adapters=("$rust/sv_multicast_hw_target.c")
        property=recipients ;;
    *) exit 2 ;;
esac
export HW_ORIGINAL=$OUT/$port-original HW_DRIVER=$OUT/$port-production
if [[ $mode == generate ]]; then
    case $#:$* in
        0:|1:--check) ;;
        *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;;
    esac
    if [[ $port == sv_multicast_hw ]]; then
        for fn in Multicast MulticastSpecific StopSound UpdateSoundPos StartSound \
                  StartParticle StartParticle2 StartParticle3 StartParticle4 StartRainEffect; do
            flags+=("-DSV_$fn=c_SV_$fn")
        done
    fi
    cargo build --release --offline --features "$dependencies" --manifest-path "$rust/Cargo.toml" \
        --target-dir "$OUT/deps"
    cc "${flags[@]}" "${sources[@]}" "${original[@]}" "$OUT/deps/release/libengine_rs.a" \
        "$gc" -lm -o "$HW_ORIGINAL"
    timeout 30 "$HW_ORIGINAL" --replay > "$OUT/$port.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$fixture" "$OUT/$port.txt"
    else
        mkdir -p "$here/fixtures"
        cp "$OUT/$port.txt" "$fixture"
    fi
    wc -lc "$fixture"
    exit 0
fi
[[ $mode == replay && ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
: "${RUST_LIB:?set RUST_LIB to the release archive}"
OUT=$OUT bash "$here/gen_fixtures.sh" --check
if [[ $port == sv_user_hw && ${VM_CALLBACKS:-0} == 1 ]]; then
    flags+=(-DVM_CALLBACKS -I"$rust")
    VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
    export VM_HOST_CHECK
fi
cc "${flags[@]}" -DREPLAY "${sources[@]}" "${adapters[@]}" "$RUST_LIB" "$gc" -lm -o "$HW_DRIVER" || exit 2
cmd=(cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/tests" --test replay)
"${cmd[@]}" --no-run || exit 2
"${cmd[@]}" -- --test-threads=1 --show-output | tee "$OUT/replay.log"
for test in frozen "$property" cpu_budget; do
    grep -Fxq "test $test ... ok" "$OUT/replay.log" || exit 2
done
