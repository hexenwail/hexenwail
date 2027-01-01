#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional -- command runs in the private engine/rust copy. Exit 1 only
# for an observed mismatch; build and infrastructure errors must exit 2.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/net_h2"
ln -s "$rust/../../common" "$work/common"
ln -s "$rust"/../{hexenworld,h2shared,hexen2} "$work/engine/"
cd "$work/engine/rust"
cp -R "$rust/src" .
ln -s "$rust"/net_{udp_socket,udp_h2}_target.c .
export CARGO_TARGET_DIR=$work/target
if [[ ${1:-} == -- ]]; then
    shift
    cp "$rust"/{Cargo.toml,build.rs} .
    run=("$@")
else
    mkdir tests
    cp "$rust/tests/shared_abi.rs" tests/
    cp -R "$rust/net_h2"/{Cargo.toml,build.rs,tests} net_h2/
    run=(replay)
fi
replay() {
    local args=(--offline --release --manifest-path net_h2/Cargo.toml --test replay)
    local target exe status
    local tests=()
    for target in client dedicated; do
        local dir=$CARGO_TARGET_DIR/$target
        local opts=("${args[@]}" --target-dir "$dir")
        if [[ $target == dedicated ]]; then opts+=(--features h2ded_target); fi
        cargo test "${opts[@]}" --no-run || return 2
        for exe in "$dir"/release/deps/replay-*; do
            if [[ -f $exe && -x $exe ]]; then break; fi
        done
        [[ -x $exe && -f $exe ]] || return 2
        tests+=("$exe")
    done
    # Both variants must compile before a mismatch can count as a kill.
    for exe in "${tests[@]}"; do
        status=0
        "$exe" || status=$?
        case $status in
            0) ;;
            101|134|139|142) return 1 ;;
            *) return 2 ;;
        esac
    done
}
"${run[@]}"
killed=0
mutant() {
    local file=$1 label=$2 edit=$3 status=0
    local src=src/$file.rs
    sed "$edit" "$rust/$src" >"$src"
    if cmp -s "$rust/$src" "$src"; then echo "missed edit: $label" >&2; exit 2; fi
    "${run[@]}" >"$work/log" 2>&1 || status=$?
    cp "$rust/$src" "$src"
    if [[ $status != 1 ]]; then
        cat "$work/log" >&2
        echo "mutant $label survived or failed to build ($status)" >&2
        exit 1
    fi
    echo "killed: $label"
    killed=$((killed + 1))
}
mutant net_bsd_h2 order 's/\[driver!(Loop), driver!(Datagram)\]/[driver!(Datagram), driver!(Loop)]/'
mutant net_bsd_h2 dedicated-count 's/net_numdrivers: c_int = 1;/net_numdrivers: c_int = 2;/'
mutant net_bsd_h2 land-control 's/control_sock: 0/control_sock: 1/'
mutant net_bsd_h2 read-slot 's/read: Some(udp::read)/read: Some(udp::write)/'
mutant net_bsd_h2 datagram-slot 's/send_message: Some(Datagram_SendMessage)/send_message: Some(Datagram_SendUnreliableMessage)/'
mutant net_loop_h2 hostname 's/if host == c"UNNAMED"/if host != c"UNNAMED"/'
mutant net_loop_h2 users 's/cache.users = users;/cache.users = users + 1;/'
mutant net_loop_h2 pending 's/LOCAL_CONNECT_PENDING = false;/LOCAL_CONNECT_PENDING = true;/'
mutant net_loop_h2 reliable 's/if reliable { 1 } else { 2 }/if reliable { 2 } else { 1 }/'
mutant net_loop_h2 framing 's/(value + 3) \& !3/(value + 1) \& !1/'
mutant net_loop_h2 busy 's/(\*sock).can_send = 0 }/(*sock).can_send = 1 }/'
mutant net_loop_h2 ack 's/\&\& ret == 1/\&\& ret == 2/'
mutant net_loop_h2 close 's/if sock.driverdata.is_null() { 0 }/if sock.driverdata.is_null() { 1 }/'
mutant net_udp_h2 family 's/if left != right/if left != left/'
mutant net_udp_h2 partial 's/if num > 255/if num >= 255/'
mutant net_udp_h2 port 's/set_port(addr, (port as u16).to_be())/set_port(addr, (port as u16).wrapping_add(1).to_be())/'
mutant net_udp_h2 bad-read 's/if err.would_block() || err.refused()/if !err.would_block() || err.refused()/'
mutant net_udp_h2 write 's/sys::send_to(fd, buf, len, addr.cast())/sys::send_to(fd, buf, len - 1, addr.cast())/'
mutant net_udp_h2 truncate 's/sys::recv_from(fd, buf, len, addr.cast())/sys::recv_from(fd, buf, len - 1, addr.cast())/'
mutant net_udp_h2 broadcast 's/Unable to make socket broadcast capable/Unable to broadcast/'
mutant net_udp_h2 bind 's/store_endpoint(\&raw mut addr, ip, (port as u16).to_be())/store_endpoint(\&raw mut addr, ip, 0)/'
mutant net_udp_h2 available 's/tcpipAvailable = 1/tcpipAvailable = 0/'
mutant net_udp_h2 local 's/Some(local)/Some(0)/'
mutant net_udp_h2 shutdown 's/close_socket(CONTROL_SOCKET)/listen(0)/'
echo "killed $killed transport mutants"
