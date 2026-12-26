#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/net_udp_hw"
ln -s "$rust/../../common" "$work/common"
ln -s "$rust"/../{hexenworld,h2shared,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -r "$rust"/src .
cp "$rust"/{build.rs,Cargo.toml,Cargo.lock} .
mkdir tests
cp "$rust"/tests/hw_replay{,_build}.rs tests/
ln -s "$rust"/{net_udp_hw_target.c,net_udp_socket_target.c} .
export CARGO_TARGET_DIR=$work/target
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    cp -r "$here/.."/{Cargo.toml,build.rs,tests} net_udp_hw/
    run=(replay)
fi
replay() {
    local args=(--offline --release --manifest-path net_udp_hw/Cargo.toml --test replay)
    cargo test "${args[@]}" --no-run || return 2
    timeout -k 5 60 cargo test "${args[@]}" || return 1
}
"${run[@]}"
mutant() {
    local label=$1 edit=$2 status=0
    sed "$edit" "$rust/src/net_udp_hw.rs" > src/net_udp_hw.rs
    cmp -s "$rust/src/net_udp_hw.rs" src/net_udp_hw.rs && exit 2
    "${run[@]}" > "$work/log" 2>&1 || status=$?
    if [[ $status != 1 ]]; then
        cat "$work/log" >&2
        echo "mutant $label survived or failed to build ($status)" >&2
        exit 1
    fi
    echo "killed: $label"
}
mutant identity 's/endpoint(a).compare(\&endpoint(b)) == 0/(*a).ip == (*b).ip/'
mutant base 's/((\*a).ip == (\*b).ip)/((*a).port == (*b).port)/'
mutant padding 's/endpoint(a).compare(\&endpoint(b)) == 0/*a == *b/'
mutant last-colon '/sadr.sin_port = (atoi/a\                break;'
mutant port 's/(atoi(copy.as_ptr().add(i + 1)) as u16).to_be()/(atoi(copy.as_ptr().add(i + 1)) as u16).wrapping_add(1).to_be()/'
mutant formatting 's/let s = (\&raw mut BASE_STRING)/let s = (\&raw mut ADR_STRING)/'
mutant boundary 's/if ret as usize == MAX_UDP_PACKET/if ret as usize > MAX_UDP_PACKET/'
mutant message 's/cursize = outlen;/cursize = outlen + 1;/'
mutant sender 's/sockadr_to_netadr(\&from, NetUDP_TargetFrom());/sockadr_to_netadr(\&from, NetUDP_TargetLocalAdr());/'
mutant loopback 's/127, 0, 0, 1/127, 0, 0, 2/'
mutant send 's/^            outlen,$/            outlen - 1,/'
mutant readable 's/NetUDP_WaitReadable(NET_SOCKET, sec, usec)/NetUDP_WaitReadable(NET_SOCKET, sec, usec) + 1/'
mutant rebind 's/address.sin_port = (port as u16).to_be();/address.sin_port = 0;/'
mutant drained '/if err == sys::EWOULDBLOCK_ERR {/a\                (*NetUDP_TargetMessageBuf()).cursize = 0;'
