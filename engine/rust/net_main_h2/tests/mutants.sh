#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# -- command runs from a private engine/rust. Only exit 1 means mismatch.
set -euo pipefail
rust=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/net_main_h2"
ln -s "$rust/../../common" "$work/common"
ln -s "$rust"/../{hexenworld,h2shared,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -R "$rust/src" "$rust"/{build.rs,Cargo.toml} .
cp -R "$rust/net_main_h2/tests" net_main_h2/
export CARGO_TARGET_DIR=$work/target
if [[ ${1:-} == -- ]]; then
    shift
    (($#)) || exit 2
    run=("$@")
else
    mkdir tests
    cp "$rust/tests/shared_abi.rs" tests/
    cp "$rust/net_main_h2"/{build.rs,Cargo.toml} net_main_h2/
    run=(replay)
fi

replay() {
    local variant dir bin status result=0
    local args=(--release --offline --manifest-path net_main_h2/Cargo.toml --test replay)
    for variant in client h2ded; do
        dir=$CARGO_TARGET_DIR/$variant
        if [[ $variant == h2ded ]]; then args+=(--features h2ded_target); fi
        cargo test "${args[@]}" --target-dir "$dir" --no-run || return 2
        for bin in "$dir"/release/deps/replay-*; do
            if [[ -f $bin && -x $bin ]]; then break; fi
        done
        [[ -f $bin && -x $bin ]] || return 2
        status=0
        timeout 30 "$bin" || status=$?
        case $status in
            0) ;;
            # 77 in the test process (not its double-free child) is an
            # unexpected Sys_Error, e.g. freeing a node lost by a bad splice.
            77|101|134|139) result=1 ;;
            *) return 2 ;;
        esac
    done
    return "$result"
}

"${run[@]}"
killed=0
src=src/net_main_h2.rs
mutant() {
    local name=$1 edit=$2 status=0
    sed "$edit" "$rust/$src" >"$src"
    if cmp -s "$src" "$rust/$src"; then echo "missed edit: $name" >&2; exit 2; fi
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    if [[ $status != 1 ]]; then
        cat "$work/log" >&2
        echo "$name survived or failed to build/run (status $status)" >&2
        exit 1
    fi
    echo "killed: $name"
    killed=$((killed + 1))
}
mutant sample 's/let now = unsafe { Sys_DoubleTime() };/let now = unsafe { Sys_DoubleTime() } + 0.25;/'
mutant local-slot 's/limit + (local != 0) as c_int/limit/'
mutant allocation 's/c"qsocket"/c"socket"/'
mutant disconnected 's/\.disconnected = 1;/.disconnected = 0;/'
mutant maxclients 's/net_activeconnections >=/net_activeconnections >/'
mutant active-link 's/\.next = active;/.next = ptr::null_mut();/'
mutant unlink 's/\*link = (\*sock).next;/*link = ptr::null_mut();/'
mutant error 's/%s: not active/%s: inactive/'
mutant address 's/UNSET ADDRESS/UNSET address/'
mutant address-alias 's/address.cast()/c"UNSET ADDRESS".as_ptr()/'
mutant status-time 's/(\*sock).connecttime }/(*sock).connecttime + 1.0 }/'
mutant driver 's/\.driver = level;/.driver = 0;/'
mutant driverdata '/\.driverdata = ptr::null_mut();/d'
mutant send-next '/\.send_next = 0;/d'
mutant ack '/\.ack_sequence = 0;/d'
mutant receive '/\.unreliable_receive_sequence = 0;/d'
mutant send-length '/\.send_message_length = 0;/d'
mutant receive-length '/\.receive_message_length = 0;/d'
mutant payload 's/\.receive_sequence = 0;/.receive_sequence = 0; sock.receive_message[32767] = 0;/'
mutant clock 's/let deadline = unsafe { Sys_DoubleTime()/let deadline = unsafe { SetNetTime()/'
mutant ties 's/next_time >= deadline/next_time > deadline/'
mutant due 's/next_time > net_time/next_time >= net_time/'
mutant callback-link 's/node = unsafe { (\*node).next };/node = unsafe { POLLS };/'
echo "killed $killed socket/poll mutants"
