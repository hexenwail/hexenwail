#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash build.sh original "$work"
for target in h2 h2-checked hw; do
    "$work/$target" > "$work/$target.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$target.txt" "$work/$target.txt"
    else
        mkdir -p fixtures
        cp "$work/$target.txt" fixtures/
    fi
done
