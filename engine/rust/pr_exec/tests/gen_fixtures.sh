#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
tests=engine/rust/pr_exec/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
if [[ ${1:-} == --images ]]; then
    if [[ -z ${VM_GAMECODE:-} ]]; then
        gamecode=$(nix build .#gamecode --no-link --print-out-paths)
        export VM_GAMECODE="$gamecode/share/hexenwail"
    fi
    shift
fi
bash "$tests/build.sh" original "$work"
mkdir -p "$tests/fixtures"
for target in h2 hw; do
    "$work/$target" > "$work/raw"
    grep -E '^(ops|random|frame|flow|entity) ' "$work/raw" >"$work/$target.txt"
    files=("$target.txt")
    if [[ -n ${VM_GAMECODE:-} ]]; then
        grep -E '^(image|program) ' "$work/raw" >"$work/$target-images.txt"
        files+=("$target-images.txt")
    fi
    for file in "${files[@]}"; do
        if ((check)); then diff -u "$tests/fixtures/$file" "$work/$file"
        else cp "$work/$file" "$tests/fixtures/"; fi
    done
done
