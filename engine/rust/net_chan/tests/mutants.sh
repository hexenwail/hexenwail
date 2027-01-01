#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/net_chan"
ln -s "$rust/../../common" "$work/common"
ln -s "$rust"/../{hexenworld,h2shared,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -r "$rust"/src .
cp "$rust"/{build.rs,Cargo.toml,Cargo.lock} .
mkdir tests
cp "$rust"/tests/{hw_replay,hw_replay_build,shared_abi}.rs tests/
export CARGO_TARGET_DIR=$work/target
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp -r "$here/.."/{Cargo.toml,build.rs,tests} net_chan/
    run=(replay)
fi
replay() {
    local args=(--offline --release --manifest-path net_chan/Cargo.toml --test replay)
    cargo test "${args[@]}" --no-run || return 2
    timeout -k 5 60 cargo test "${args[@]}" || return 1
}
"${run[@]}"
mutant() {
    local label=$1 edit=$2 status=0
    sed "$edit" "$rust/src/net_chan.rs" > src/net_chan.rs
    cmp -s "$rust/src/net_chan.rs" src/net_chan.rs && exit 2
    "${run[@]}" > "$work/log" 2>&1 || status=$?
    if [[ $status != 1 ]]; then
        cat "$work/log" >&2
        echo "mutant $label survived or failed to build ($status)" >&2
        exit 1
    fi
    echo "killed: $label"
}
mutant register 's/SHOWDROP);/SHOWPACKETS);/'
mutant oob 's/senddata, -1/senddata, 0/'
mutant rate 's/2500\.0/2501.0/'
mutant last 's/last_received = realtime as f32/last_received = 1.1 * realtime as f32/'
mutant budget 's/MAX_BACKUP: f64 = 200/MAX_BACKUP: f64 = 100/'
mutant fatal 's/fatal_error = 1/fatal_error = 0/'
mutant retry 's/incoming_acknowledged > /incoming_acknowledged < /'
mutant reliable 's/\*reliable_sequence \^= 1/*reliable_sequence ^= 0/'
mutant sequence 's/outgoing_sequence.wrapping_add(1)/outgoing_sequence.wrapping_add(2)/'
mutant ack-bit 's/incoming_reliable_sequence as c_uint) << 31/incoming_reliable_sequence as c_uint) << 30/'
mutant fit 's/senddata.cursize >= length/senddata.cursize > length/'
mutant ring 's/\& (MAX_LATENT - 1);/\& (MAX_LATENT - 2);/'
mutant clear 's/cleartime +=/cleartime -=/'
mutant old 's/if sequence <=/if sequence </'
mutant drops 's/drop_count += 1/drop_count += 2/'
mutant drop-opcode 's/crate::clc_ops::CLC_STRINGCMD/crate::clc_ops::CLC_MOVE/'
mutant net-drop 's/NET_DROP = drop/NET_DROP = 0/'
mutant release 's/if reliable_ack ==/if reliable_ack !=/'
mutant accept 's/good_count += 1/good_count += 0/'
mutant latency 's/OLD_AVG: f64 = 0.99/OLD_AVG: f64 = 0.98/'
