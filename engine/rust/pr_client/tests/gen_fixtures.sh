#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
case ${1:-} in
    ''|--check) ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash build.sh original "$work"
for renderer in gl soft; do
    "$work/$renderer" > "$work/$renderer.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$renderer.txt" "$work/$renderer.txt"
    else
        mkdir -p fixtures
        cp "$work/$renderer.txt" fixtures/
    fi
done
