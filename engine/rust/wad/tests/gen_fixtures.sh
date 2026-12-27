#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Freeze the one client variant of wad.c, using the Hexen II include order.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
fixture="$here/fixtures/wad.txt"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

cc -O1 -Wall -DGLQUAKE -I"$root/engine/hexen2" -I"$root/engine/h2shared" \
	-I"$root/common" "$here/gen_fixtures.c" "$root/engine/h2shared/wad.c" \
	-Wl,--wrap=free -o "$out/gen"
timeout 60 "$out/gen" >"$out/wad.txt"

case "${1:-}" in
	--check)
		diff -u "$fixture" "$out/wad.txt"
		echo 'wad fixture matches engine/h2shared/wad.c' ;;
	"") mkdir -p "$here/fixtures"; cp "$out/wad.txt" "$fixture"; wc -lc "$fixture" ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
