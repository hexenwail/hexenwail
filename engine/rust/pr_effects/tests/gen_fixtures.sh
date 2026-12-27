#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
case ${1:-} in ''|--check) ;; *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash native.sh audit "$work"
mkdir -p fixtures
for target in listen h2ded hwsv; do
    "$work/$target" > "$work/$target.txt"
    fatal=(end)
    if [[ $target == hwsv ]]; then fatal+=(class team info turn chain bolt drill); fi
    for scenario in "${fatal[@]}"; do
        status=0
        "$work/$target" "$scenario" >> "$work/$target.txt" || status=$?
        [[ $status == 42 ]] || { echo "$target: $scenario exit $status" >&2; exit 1; }
    done
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$target.txt" "$work/$target.txt"
    else
        cp "$work/$target.txt" "fixtures/$target.txt"
    fi
done
