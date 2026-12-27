#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bash "$here/native.sh" "$work"
for target in listen h2ded hwsv; do
    {
        "$work/$target"
        echo 'status normal 0'
        for test in offset slot field global function folded; do
            status=0
            "$work/$target" "$test" || status=$?
            if ((status != 77)); then
                echo "$target $test: expected Host_Error, got status $status" >&2
                exit 1
            fi
            echo "status $test $status"
        done
    } >"$work/$target.txt"
done
# All target headers must still yield the identical dictionary contract.
for target in h2ded hwsv; do diff -u "$work/listen.txt" "$work/$target.txt"; done
fixture=$here/fixtures/dictionary.txt
if [[ ${1:-} == --check ]]; then
    diff -u "$fixture" "$work/listen.txt"
else
    mkdir -p "$here/fixtures"
    cp "$work/listen.txt" "$fixture"
fi
