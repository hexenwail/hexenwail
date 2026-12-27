#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
if (( $# > 1 )) || [[ $# == 1 && $1 != --check ]]; then echo "usage: $0 [--check]" >&2; exit 2; fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash compile.sh "$work" > "$work/records"
if [[ ${1:-} == --check ]]; then
    diff -u fixtures/validate.txt "$work/records"
else
    mkdir -p fixtures
    cp "$work/records" fixtures/validate.txt
fi
