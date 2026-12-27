#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
part=${1:?inv, init or spawn}
shift
case $part in
    inv|init) files=("$part") ;;
    spawn) files=(serveronly glquake websoft) ;;
    *) exit 2 ;;
esac
if [[ -z ${OUT:-} ]]; then OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT; fi
export OUT
bash "$here/$part.sh" original "$@"
mkdir -p "$here/fixtures"
for file in "${files[@]}"; do
    dest=$here/fixtures/$file.txt
    if ((check)); then
        if [[ ${1:-} == --smoke ]]; then head -n "$(wc -l < "$OUT/$file.txt")" "$dest" > "$OUT/prefix"; dest=$OUT/prefix; fi
        diff -u "$dest" "$OUT/$file.txt"
    else
        [[ $# == 0 ]]
        cp "$OUT/$file.txt" "$dest"
    fi
done
