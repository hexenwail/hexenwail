#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
case ${1:-} in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT" "$here/fixtures"
variants=(client h2ded)
if [[ -n ${VARIANT:-} ]]; then variants=("$VARIANT"); fi
for variant in "${variants[@]}"; do
    bash "$here/driver.sh" generate "$variant" "$OUT/$variant" >"$OUT/$variant.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$here/fixtures/$variant.txt" "$OUT/$variant.txt"
    else
        cp "$OUT/$variant.txt" "$here/fixtures/"
    fi
done
