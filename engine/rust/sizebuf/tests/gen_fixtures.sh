#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
fixture="$here/fixtures/sizebuf.txt"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

cc -O1 -Wall -DGLQUAKE -I"$root/engine/hexen2" -I"$root/engine/h2shared" \
	-I"$root/common" "$here/gen_fixtures.c" "$root/engine/h2shared/sizebuf.c" -o "$out/gen"
"$out/gen" >"$out/sizebuf.txt"

case "${1:-}" in
	--check)
		diff -u "$fixture" "$out/sizebuf.txt"
		echo "sizebuf fixture matches engine/h2shared/sizebuf.c" ;;
	"") mkdir -p "$here/fixtures"; cp "$out/sizebuf.txt" "$fixture"; wc -lc "$fixture" ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
