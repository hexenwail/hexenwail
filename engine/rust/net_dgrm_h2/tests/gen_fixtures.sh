#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
kinds=(data control)
variants=(client h2ded)
if [[ $# != 0 ]]; then
    [[ $# == 2 ]] || exit 2
    kinds=("$1")
    variants=("$2")
fi
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT" "$here/fixtures"
for variant in "${variants[@]}"; do
    for kind in "${kinds[@]}"; do
        modes=(release)
        if [[ $kind == data ]]; then modes+=(debug); fi
        for mode in "${modes[@]}"; do
            key=$kind-$variant-$mode
            exe=$OUT/original-$key
            bash "$here/build.sh" original "$kind" "$variant" "$mode" "$exe"
            "$exe" trace >"$exe.txt"
            if (( check )); then
                diff -u "$here/fixtures/$key.txt" "$exe.txt"
            else
                cp "$exe.txt" "$here/fixtures/$key.txt"
            fi
        done
    done
done
