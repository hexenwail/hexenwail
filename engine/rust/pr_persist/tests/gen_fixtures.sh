#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash "$here/native.sh" "$work"
for target in h2 hw; do
    "$work/$target" >"$work/$target.txt"
    fixture=$here/fixtures/$target.txt
    if [[ ${1:-} == --check ]]; then
        diff -u "$fixture" "$work/$target.txt"
    else
        mkdir -p "$here/fixtures"
        cp "$work/$target.txt" "$fixture"
    fi
done
