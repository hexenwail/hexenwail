#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run from a private source tree. A command after -- runs there instead of
# the replay and must return 1 only for a behavioral mismatch, 2 for errors.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/src"
ln -s "$here/../../../common" "$work/common"
for dir in hexen2 h2shared; do ln -s "$here/../../$dir" "$work/engine/$dir"; done
cd "$work/engine/rust"
cp "$here"/../src/{lib,net_win_h2,net_udp_h2,net_udp_socket,net_ipv4,net_bsd_h2,net_loop_h2,sizebuf,server_client_h2,edict_h2,client_static,fs_handle,cvar}.rs src/
cp "$here"/../net_udp_{socket,h2}_target.c .
mkdir net_win_h2
cp -R "$here/tests" net_win_h2/
export CARGO_TARGET_DIR="$work/target"

replay() {
    local variant rc=0
    local args=(--release --offline --no-default-features --manifest-path net_win_h2/Cargo.toml --test replay)
    local variants=(net_loop_h2 "net_loop_h2,winsock2" h2ded_target "h2ded_target,winsock2")
    # Even a client kill cannot hide a dedicated-only compiler or linker error.
    for variant in "${variants[@]}"; do
        cargo test "${args[@]}" --features "$variant" --no-run || return 2
    done
    for variant in "${variants[@]}"; do
        cargo test "${args[@]}" --features "$variant" >"$work/run" 2>&1 || rc=$?
        if ((rc != 0)); then
            cat "$work/run"
            grep -q '^test result: FAILED' "$work/run" || return 2
            return 1
        fi
    done
}
if [[ ${1:-} == -- ]]; then
    shift
    kill_cmd=("$@")
else
    cp "$here"/{Cargo.toml,build.rs} net_win_h2/
    kill_cmd=(replay)
fi
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log" >&2; echo 'Broken baseline' >&2; exit 2; }

# file|description|literal old|literal new (each match must be unique)
mutants=(
    'net_win_h2|startup failure is retried|winsock_initialized = -1;|winsock_initialized = 0;'
    'net_win_h2|nested startup calls WSAStartup|if winsock_initialized == 0 {\n        let err|if winsock_initialized >= 0 {\n        let err'
    'net_win_h2|cleanup with an outstanding reference|if winsock_initialized == 0 { WSACleanup|if winsock_initialized <= 1 { WSACleanup'
    'net_win_h2|cancel at exactly two seconds|BLOCK_TIME > 2.0|BLOCK_TIME >= 2.0'
    'net_win_h2|discard the pumped message result|((*H2UDP_Hooks).pump)() as isize|{ ((*H2UDP_Hooks).pump)(); 0 }'
    'net_win_h2|lose last error before unhook|let err = sys::last_error();|let err = 0;'
    'net_win_h2|consume pending packet|4096, H2UDP_MSG_PEEK|4096, 0'
    'net_win_h2|reject zero-byte datagrams|== SOCKET_ERROR {|<= 0 {'
    'net_udp_socket|disable nonblocking mode|as c_int, &mut 1)|as c_int, &mut 0)'
    'net_udp_socket|truncate send destination|to, ADDR_LEN)|to, ADDR_LEN - 1)'
    'net_udp_h2|ignore -noudp|c"-noudp"|c"-noudp2"'
    'net_udp_h2|dedicated console flags|let address_flags = 4;|let address_flags = 6;'
    'net_udp_h2|swap address option precedence|let mut i = COM_CheckParm(c"-ip"|let mut i = COM_CheckParm(c"-bindip"'
    'net_udp_h2|bad advertised address accepted|if LOCAL_ADDR == u32::MAX {|if false {'
    'net_udp_h2|leak failed startup reference|wins::cleanup();\n        return|return'
    'net_udp_h2|nonfatal bind after startup|if tcpipAvailable != 0 {|if false {'
    'net_udp_h2|listen failure is ignored|if ACCEPT_SOCKET == INVALID_SOCKET {\n            Sys_Error|if false {\n            Sys_Error'
    'net_udp_h2|read reports connection refused|err == sys::ECONNREFUSED_ERR|err == 0'
    'net_udp_h2|write reports would-block|if err == sys::EWOULDBLOCK_ERR { return 0; }|if false { return 0; }'
    'net_udp_h2|allow multiple broadcast sockets|if BROADCAST_SOCKET != 0 {|if false {'
    'net_udp_h2|keep closed broadcast socket|if fd == BROADCAST_SOCKET {|if false {'
    'net_udp_h2|allow 256 in partial address|if num > 255|if num > 256'
    'net_udp_h2|shorten reverse DNS copy|(*hostent).name, 63|(*hostent).name, 62'
    'net_ipv4|ignore port mismatch|(self.port != other.port) as c_int|0'
    'net_bsd_h2|wrong LAN driver name|c"TCPIP"|c"TCP"'
    'net_bsd_h2|swap LAN write callback|write: Some(udp::write)|write: Some(udp::read)'
    'net_bsd_h2|wrong datagram callback|can_send_message: Some(Datagram_CanSendMessage)|can_send_message: Some(Datagram_CanSendUnreliableMessage)'
    'net_bsd_h2|wrong loopback callback|can_send_message: Some(crate::net_loop_h2::Loop_CanSendMessage)|can_send_message: Some(crate::net_loop_h2::Loop_CanSendUnreliableMessage)'
)
survived=0
for mutant in "${mutants[@]}"; do
    IFS='|' read -r file name before after <<<"$mutant"
    BEFORE=$before AFTER=$after perl -0777 -pe '
        my ($from, $to) = @ENV{qw(BEFORE AFTER)};
        s/\\n/\n/g for $from, $to;
        die "expected one match for $from\n" unless s/\Q$from\E/$to/g == 1;
    ' "$here/../src/$file.rs" >"src/$file.rs" || exit 2
    rc=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
    cp "$here/../src/$file.rs" "src/$file.rs"
    case $rc in
        0) echo "SURVIVED: $name"; ((survived+=1)) ;;
        1) echo "killed: $name" ;;
        *) cat "$work/log" >&2; echo "Broken mutant: $name" >&2; exit 2 ;;
    esac
done
((survived == 0)) || exit 1
echo "PASS: all ${#mutants[@]} mutants killed"
