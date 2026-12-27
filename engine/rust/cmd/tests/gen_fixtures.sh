#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [[ $# -gt 1 || ${1:-} != '' && $1 != --check ]]; then
    echo "usage: $0 [--check]" >&2
    exit 2
fi
GENERATE=1 bash "$here/build_native.sh" "$work"
if [[ ${1:-} == --check ]]; then
    for arm in client nosound h2ded hwsv; do
        diff -u "$here/fixtures/$arm.txt" "$work/$arm.txt"
    done
else
    mkdir -p "$here/fixtures"
    cp "$work"/*.txt "$here/fixtures/"
fi
