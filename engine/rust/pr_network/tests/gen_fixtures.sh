#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
case ${1:-} in ''|--check) ;; *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash native.sh audit "$work"
mkdir -p fixtures
for target in h2 hw; do
    "$work/$target" > "$work/$target.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$target.txt" "$work/$target.txt"
    else
        cp "$work/$target.txt" "fixtures/$target.txt"
    fi
done
