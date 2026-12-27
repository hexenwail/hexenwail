#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
src=engine/rust/pr_boundary/tests
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash "$src/build.sh" original "$work"
mkdir -p "$src/fixtures"
for target in listen h2ded hwsv; do
    while read -r test; do
        expected=0
        if [[ $target != listen && $test != resume && $test != *-ok ]]; then expected=77; fi
        status=0
        "$work/$target" "$test" > "$work/case" 2>&1 || status=$?
        if ((status != expected)); then
            cat "$work/case" >&2
            echo "$target $test: expected $expected, got $status" >&2
            exit 1
        fi
        printf 'case %s %d\n' "$test" "$status"
        cat "$work/case"
    done < "$work/$target.cases" > "$work/$target.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$src/fixtures/$target.txt" "$work/$target.txt"
    else
        cp "$work/$target.txt" "$src/fixtures/"
    fi
done
