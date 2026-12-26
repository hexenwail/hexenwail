#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Regenerate or audit the frozen intrusive lists from h2shared/link_ops.c.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
fixture="$here/fixtures/link_ops.txt"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

cc -O1 -Wall -DGLQUAKE -I"$root/engine/hexen2" -I"$root/engine/h2shared" \
	-I"$root/common" "$here/gen_fixtures.c" "$root/engine/h2shared/link_ops.c" -o "$out/gen"
"$out/gen" >"$out/link_ops.txt"

case "${1:-}" in
	--check)
		diff -u "$fixture" "$out/link_ops.txt"
		echo "link_ops fixture matches engine/h2shared/link_ops.c" ;;
	"") mkdir -p "$here/fixtures"; cp "$out/link_ops.txt" "$fixture"; wc -lc "$fixture" ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
