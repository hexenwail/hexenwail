#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
h2=$root/engine/hexen2
flags=(-std=gnu11 -O1 -Wall -fno-strict-aliasing -D_GNU_SOURCE -DGENERATE
       -I"$here" -I"$h2" -I"$root/engine/h2shared" -I"$root/common")
for variant in client h2ded; do
    if [[ $variant == client ]]; then
        target=(-DGLQUAKE "$h2/net_loop.c")
    else
        target=(-DSERVERONLY)
    fi
    for api in legacy winsock2; do
        mode=("${target[@]}")
        if [[ $api == winsock2 ]]; then mode+=(-D_USE_WINSOCK2); fi
        cc "${flags[@]}" "${mode[@]}" "$h2/net_win.c" "$h2/net_wins.c" \
            "$here/gen_fixtures.c" "$here/scenarios.c" -o "$work/transport"
        for scenario in tables packets options lookup startup failures bad-ip bad-local bind-fatal listen-fatal broadcast-fatal; do
            case $scenario in bad-*|*-fatal) expected=71 ;; *) expected=0 ;; esac
            status=0
            "$work/transport" "$scenario" >"$work/trace" || status=$?
            if [[ $status != "$expected" ]]; then
                cat "$work/trace" >&2
                echo "FAIL: $variant $api $scenario returned $status, expected $expected" >&2
                exit 1
            fi
            echo "@@ $variant $api $scenario $status"
            cat "$work/trace"
        done
    done
done >"$work/records"
file=$here/fixtures/net_win_h2.txt
case ${1:-} in
    --check) diff -u "$file" "$work/records" ;;
    '') mkdir -p "$here/fixtures"; cp "$work/records" "$file" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
