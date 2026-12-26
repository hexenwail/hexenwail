#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-pr-builtins.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features pr_exec_live,mathlib,strlcpy,strlcat
for host in listen h2ded hwsv; do
    case $host in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    for lane in c rust; do
        live=()
        if [[ $lane == rust ]]; then live=(-DPR_EXEC_LIVE); fi
        cc -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
            -Wall -Werror "${flags[@]}" "${live[@]}" -Iengine/h2shared -Iengine/rust -Icommon \
            engine/rust/pr_builtins/tests/diff.c "$work/target/release/libengine_rs.a" \
            -Wl,--gc-sections -lm -o "$work/$lane"
        scenarios=(success bounds bad-string full empty late channel)
        if [[ $host == hwsv ]]; then scenarios+=(prints name-index string-index bad-dest late-print); fi
        for scenario in "${scenarios[@]}"; do
            rc=0
            "$work/$lane" "$scenario" > "$work/$lane.$scenario" || rc=$?
            case $scenario in
                success|prints) want=0 ;;
                bad-string|channel) want=78 ;;
                *) want=77 ;;
            esac
            if (( rc != want )); then
                echo "$host $lane $scenario: expected $want, got $rc" >&2
                exit 1
            fi
            if [[ $lane == rust ]]; then
                cmp "$work/c.$scenario" "$work/rust.$scenario"
            fi
        done
    done
    echo "$host: builtin return words, edicts, traces, host actions and errors match"
done
