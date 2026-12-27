#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
tests=engine/rust/snd_playback/tests
fixture=$tests/fixtures/playback.txt
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CC:-cc}" -std=gnu11 -O2 -fwrapv -ffp-contract=off -ffunction-sections -fdata-sections \
    -DWEBQUAKE -DWEBSOFT -Icommon -Iengine/hexen2 -Iengine/h2shared -Iengine/rust \
    "$tests/gen_fixtures.c" engine/h2shared/common.c common/{qsnprint,strlcpy,strlcat}.c \
    -Wl,--gc-sections -lm -o "$work/gen"
"$work/gen" >"$work/playback.txt"
case ${1:-} in
    --check) diff -u "$fixture" "$work/playback.txt" ;;
    '') mkdir -p "$tests/fixtures"; cp "$work/playback.txt" "$fixture"; wc -lc "$fixture" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
