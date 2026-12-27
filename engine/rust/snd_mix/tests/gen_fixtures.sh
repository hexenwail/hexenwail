#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -O3 -fwrapv -fno-strict-aliasing -ffp-contract=off -Wall -Wextra -Werror
       -DWEBSOFT -DWEBQUAKE -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust)
fixture=engine/rust/snd_mix/tests/driver.c
cc "${flags[@]}" -DORACLE "$fixture" -lm -o "$work/oracle"
cc "${flags[@]}" -DPRE_SURROUND "$fixture" -lm -o "$work/pre22"
"$work/oracle" 8 > "$work/records"
"$work/pre22" 2 > "$work/pre22.txt"
cmp -n "$(wc -c < "$work/pre22.txt")" "$work/records" "$work/pre22.txt"
file=engine/rust/snd_mix/tests/fixtures/mix.txt
case ${1:-} in
    --check) diff -u "$file" "$work/records" ;;
    '') mkdir -p "${file%/*}"; cp "$work/records" "$file" ;;
    *) exit 2 ;;
esac
