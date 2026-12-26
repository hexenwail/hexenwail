#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
if (( $# > 1 )) || [[ $# == 1 && $1 != --check ]]; then echo "usage: $0 [--check]" >&2; exit 2; fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash compile.sh "$work"
for renderer in gl gles software; do
    printf 'C %s: ' "$renderer" >&2
    "$work/core-$renderer" > "$work/core-$renderer.txt"
    "$work/brush-$renderer" > "$work/brush-$renderer.txt"
    if [[ $renderer != gles ]]; then "$work/alias-$renderer" > "$work/alias-$renderer.txt"; fi
done
# The two GL layouts and all three submodel readers must agree.
diff -u "$work"/core-{gl,gles}.txt
diff -u "$work"/brush-{gl,gles}.txt
diff -u "$work"/brush-{gl,software}.txt
mkdir -p fixtures
for file in core-{gl,software} alias-{gl,software} brush-gl; do
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$file.txt" "$work/$file.txt"
    else
        cp "$work/$file.txt" "fixtures/$file.txt"
    fi
done
