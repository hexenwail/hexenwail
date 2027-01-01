#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# In the pre-retirement tree use: tests/mutants.sh -- bash tests/run_diff_harness.sh
set -euo pipefail
cd "$(dirname "$0")/.."
rust=$(cd .. && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
ln -s "$rust/../hexenworld" "$work/"
cp -r "$rust"/{src,build.rs,Cargo.toml} "$work/rust/"
export VM_CALLBACKS=0 VARIANT=hwsv OUT=$work/run RUST_LIB=$work/target/release/libengine_rs.a
run=(bash tests/replay.sh)
failure=101
if [[ ${1:-} == -- ]]; then shift; run=("$@"); failure=1; fi
check() {
    local status=0
    cargo build --release --offline -j1 --features sv_multicast_hw \
        --manifest-path "$work/rust/Cargo.toml" --target-dir "$work/target" || exit 2
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    if [[ $1 == baseline && $status == 0 ]]; then return; fi
    if [[ $1 != baseline && $status == "$failure" ]] &&
        grep -E '(diff_harness|gen_fixtures)\.c:[0-9]+: [A-Z_0-9]+( stage size [0-9]+)?: |fixture mismatch:' "$work/log"; then
        echo "killed: $1"
    else
        cat "$work/log" >&2
        echo "$1: survived or failed outside replay (status $status)" >&2
        exit 2
    fi
}
mutate() {
    local src=src/${3:-sv_multicast_hw}.rs
    sed "$2" "$rust/$src" > "$work/rust/$src"
    if cmp -s "$rust/$src" "$work/rust/$src"; then echo "missed: $1" >&2; exit 2; fi
    check "$1"
    cp "$rust/$src" "$work/rust/$src"
}
check baseline
mutate spectator '/^pub(crate) fn hw_client_slots(/,/^}/s/0\.\.shared_consts::HW_MAX_CLIENTS/& - 1/' lib
mutate height 's/point\[2\] += 16.0/point[2] += 15.0/'
mutate terminal-source 's/n <= count/n < count/'
mutate packed-stride 's/super::align_up(row_bytes(leaves), 4)/row_bytes(leaves)/' lib
mutate terminal-listener 's/(bit < count).then/(bit + 1 < count).then/' lib
mutate missing-listener '/crate::pvs::leaf/s/unwrap_or(true)/unwrap_or(false)/'
mutate visibility 's/PVS_R => (false, leaf)/PVS_R => (true, leaf)/'
mutate specific 's/clients \& bit != 0/clients \& bit == 0/'
mutate reliability 's/to >= ALL_R/to > ALL_R/'
mutate attenuation 's/units: 32.0/units: 64.0/' lib
mutate precache 's/lookup(sample, precache, slots)/lookup(sample, precache, slots.start..slots.end - 1)/' sv_precache_index
mutate precache-zero 's/0\.\.MAX_SOUNDS as c_int/1..MAX_SOUNDS as c_int/'
mutate precache-overflow 's/if overflowed()/if !overflowed()/' sv_precache_index
mutate brush 's/if brush { center }/if brush { origin }/'
mutate stop-route 's/(SVC_STOPSOUND, ALL_R)/(SVC_STOPSOUND, ALL)/'
mutate update-route 's/(HW_SVC_SOUND_UPDATE_POS, PHS)/(HW_SVC_SOUND_UPDATE_POS, PVS)/'
mutate update-center 's/write_coords(msg, center.as_ptr())/write_coords(msg, origin.as_ptr())/'
mutate particle-opcode 's/Particle::Box => HW_SVC_PARTICLE3/Particle::Box => HW_SVC_PARTICLE4/'
mutate particle-route '/fn dispatch_particle(/,/^}/s/SV_Multicast(org, PVS)/SV_Multicast(org, PHS)/'
mutate rain 's/y_dir as f32/x_dir as f32/'
