#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
fixture=$here/fixtures/cvar.txt
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# cvar.c has no H2W / SERVERONLY arm. Use the client's include order.
cc -O1 -Wall -Wno-unused-function -DGLQUAKE \
	-I"$root/engine/hexen2" -I"$root/engine/h2shared" -I"$root/common" \
	"$here/gen_fixtures.c" "$root/engine/h2shared/cvar.c" \
	"$root/common/qsnprint.c" "$root/common/strlcpy.c" -lm -o "$work/gen"
"$work/gen" >"$work/cvar.txt"
case ${1:-} in
	--check) diff -u "$fixture" "$work/cvar.txt" ;;
	'') mkdir -p "$here/fixtures"; cp "$work/cvar.txt" "$fixture" ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
