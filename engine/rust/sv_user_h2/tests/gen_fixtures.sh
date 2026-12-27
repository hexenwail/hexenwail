#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
variants=(client h2ded)
case $#:$* in
    0:) mkdir -p "$here/fixtures" ;;
    1:--check) ;;
    '2:--check client'|'2:--check h2ded') variants=("$2") ;;
    *) echo "usage: $0 [--check [client|h2ded]]" >&2; exit 2 ;;
esac
for variant in "${variants[@]}"; do
    bash "$here/native.sh" audit "$variant" "$work"
    for driver in default aot; do
        file=$here/fixtures/$variant-$driver.txt
        timeout 30 "$work/$driver" > "$work/records"
        if [[ ${1:-} == --check ]]; then
            diff -u "$file" "$work/records"
        else
            cp "$work/records" "$file"
        fi
        wc -lc "$file"
    done
    if [[ -n ${CPU_FILE:-} ]]; then timeout 30 "$work/default" --bench > "$CPU_FILE"; fi
done
