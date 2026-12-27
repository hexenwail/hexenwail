#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Four native table/API configurations, with deterministic Winsock calls.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
crate=$root/engine/rust
port=$crate/net_win_h2
work=${WORKDIR:-$(mktemp -d)}
if [[ -z ${WORKDIR:-} ]]; then trap 'rm -rf "$work"' EXIT; fi
mkdir -p "$work"

bash "$port/tests/gen_fixtures.sh" --check
records=$port/tests/fixtures/net_win_h2.txt
[[ $(grep -c '^@@ ' "$records") == 44 && $(grep -c '^fatal refs=' "$records") == 20 ]] || {
    echo 'FAIL: expected 4 table records, 20 normal and 20 fatal scenarios' >&2; exit 1;
}

# The host engine normally links BSD sockets. Check the Windows exports on
# the two production archives built with the corresponding feature sets.
for variant in client h2ded; do
    if [[ $variant == client ]]; then target=net_loop_h2; else target=h2ded_target; fi
    cargo build --offline --release --manifest-path "$crate/Cargo.toml" \
        --target-dir "$work/target" --features "net_win_h2,$target"
    nm -g "$work/target/release/libengine_rs.a" 2>"$work/nm.log" |
        awk 'NF >= 3 && $(NF-1) ~ /^[BDRST]$/ { sub(/^_/, "", $NF); print $NF }' >"$work/symbols"
    {
        echo net_drivers; echo net_numdrivers; echo net_landrivers; echo net_numlandrivers
        echo winsock_initialized; echo H2UDP_BlockingHook
        grep -oE 'WINS_[[:alnum:]_]+' "$root/engine/hexen2/net_wins.h"
        if [[ $variant == client ]]; then grep -oE 'Loop_[[:alnum:]_]+' "$root/engine/hexen2/net_loop.h"; fi
    } | sort -u >"$work/expected"
    grep -E '^(WINS_|UDP_|Loop_|net_(num)?(lan)?drivers$|winsock_initialized$|H2UDP_BlockingHook$)' \
        "$work/symbols" | sort >"$work/actual"
    diff -u "$work/expected" "$work/actual"

    for api in legacy winsock2; do
        features=$target
        if [[ $api == winsock2 ]]; then features+=,winsock2; fi
        cargo test --release --offline --no-default-features --features "$features" \
            --manifest-path "$port/Cargo.toml" --target-dir "$work/target" --test replay \
            -- --format pretty | tee "$work/$variant-$api.log"
        for test in winsock_traces address_bytes_and_port_order; do
            grep -Fxq "test $test ... ok" "$work/$variant-$api.log" || {
                echo "FAIL: $variant $api did not pass $test" >&2; exit 1;
            }
        done
        echo "PASS: Windows H2 $variant $api tables, native adapter and 10 frozen scenarios"
    done
done
