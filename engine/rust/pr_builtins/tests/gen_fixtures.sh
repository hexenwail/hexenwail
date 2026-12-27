#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash build.sh original "$work"
for host in listen h2ded hwsv; do
    scenarios=(success bounds bad-string full empty late channel)
    if [[ $host == hwsv ]]; then scenarios+=(prints name-index string-index bad-dest late-print); fi
    for scenario in "${scenarios[@]}"; do
        rc=0
        "$work/$host" "$scenario" > "$work/raw" || rc=$?
        case $scenario in
            success|prints) want=0 ;;
            bad-string|channel) want=78 ;;
            *) want=77 ;;
        esac
        if (( rc != want )); then
            echo "$host $scenario: expected $want, got $rc" >&2
            exit 1
        fi
        [[ -s $work/raw ]]
        hash=$(sha256sum < "$work/raw")
        printf '%s %s %d %s\n' "$host" "$scenario" "$rc" "${hash%% *}"
    done
done > "$work/builtins.txt"
if [[ ${1:-} == --check ]]; then
    diff -u fixtures/builtins.txt "$work/builtins.txt"
else
    mkdir -p fixtures
    cp "$work/builtins.txt" fixtures/
fi
