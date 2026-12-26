#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise both H2 driver table layouts against the Windows originals, with
# deterministic Winsock calls rather than host sockets, time or DNS.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
crate="$root/engine/rust"
tests="$crate/net_win_h2/tests"
work=${WORKDIR:-$(mktemp -d)}
mkdir -p "$work"
flags=(-std=gnu11 -O1 -Wall -fno-strict-aliasing -D_GNU_SOURCE -I"$tests"
       -I"$root/engine/hexen2" -I"$root/engine/h2shared" -I"$root/common")
for variant in client h2ded; do
    if [[ $variant == client ]]; then
        features=net_win_h2,net_loop_h2
        defs=(-DGLQUAKE)
    else
        features=net_win_h2,h2ded_target
        defs=(-DSERVERONLY)
    fi
    cargo build --offline --release --manifest-path "$crate/Cargo.toml" \
        --target-dir "$work/target" --features "$features"
    for api in legacy winsock2; do
        mode=("${flags[@]}" "${defs[@]}")
        if [[ $api == winsock2 ]]; then mode+=(-D_USE_WINSOCK2); fi
        for target in net_udp_socket net_udp_h2; do
            cc "${mode[@]}" -DTEST_SOCKET_TARGET -c "$crate/${target}_target.c" -o "$work/$target.o"
        done
        cc "${mode[@]}" "$tests/original.c" "$tests/diff_harness.c" \
            "$work/net_udp_socket.o" "$work/net_udp_h2.o" \
            "$work/target/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/transport"
        for scenario in packets options lookup startup failures bad-ip bad-local bind-fatal listen-fatal broadcast-fatal; do
            case $scenario in bad-*|*-fatal) expected=71 ;; *) expected=0 ;; esac
            for arm in c rust; do
                status=0
                "$work/transport" "$arm" "$scenario" >"$work/$arm.trace" || status=$?
                if [[ $status != "$expected" ]]; then
                    cat "$work/$arm.trace" >&2
                    echo "FAIL: $variant $api $scenario $arm returned $status, expected $expected" >&2
                    exit 1
                fi
            done
            diff -u "$work/c.trace" "$work/rust.trace" || {
                echo "FAIL: $variant $api $scenario" >&2; exit 1;
            }
        done
        echo "PASS: Windows H2 $variant $api driver tables, socket/API traces and fatal paths"
    done
done
