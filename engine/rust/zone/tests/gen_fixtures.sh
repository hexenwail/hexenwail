#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

arm() {
    local name=$1 define=$2 count=$3 i
    cc -O2 -Wall "$define" -I"$root/engine/hexen2" -I"$root/engine/h2shared" \
        -I"$root/common" "$here/gen_fixtures.c" "$root/common/strlcpy.c" -o "$out/gen"
    # Each scenario owns fresh static lists. A bad link can loop forever.
    "$out/gen" >"$out/$name.txt"
    for ((i=0; i<count; i++)); do
        timeout -k 5 30 "$out/gen" "$i" >>"$out/$name.txt"
    done
}
arm client -DGLQUAKE 7
arm serveronly -DSERVERONLY 5
for arm in client serveronly; do
    fixture="$here/fixtures/$arm.txt"
    case ${1:-} in
        --check) diff -u "$fixture" "$out/$arm.txt"; echo "$arm matches engine/h2shared/zone.c" ;;
        '') mkdir -p "$here/fixtures"; cp "$out/$arm.txt" "$fixture"; wc -lc "$fixture" ;;
        *) echo "usage: $0 [--check]" >&2; exit 2 ;;
    esac
done
