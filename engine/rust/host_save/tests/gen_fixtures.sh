#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
case ${1-} in
    ''|--check) ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash host.sh "$work" original
for target in listen h2ded; do
    if [[ ${1-} == --check ]]; then
        diff -u "$target.txt" "$work/$target.txt"
    else
        cp "$work/$target.txt" "$target.txt"
    fi
done
