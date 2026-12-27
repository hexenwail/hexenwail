#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tests=engine/rust/platform_web/tests
bash "$tests/build.sh" "$work"
export TZ=UTC
capture() {
    local want=$1 status=0
    shift
    printf 'case %s %d\n' "${1:-ok}" "$want"
    "$work/$variant" "$@" || status=$?
    if ((status != want)); then
        echo "$variant $*: expected status $want, got $status" >&2
        exit 1
    fi
}
mkdir -p "$tests/fixtures"
for variant in launcher native browser software; do
    {
        capture 0
        case $variant in
            native|browser) capture 7 init-error ;;
            software) for failure in {1..8}; do capture 7 "$failure"; done ;;
        esac
    } > "$work/$variant.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$tests/fixtures/$variant.txt" "$work/$variant.txt"
    else
        cp "$work/$variant.txt" "$tests/fixtures/"
    fi
done
