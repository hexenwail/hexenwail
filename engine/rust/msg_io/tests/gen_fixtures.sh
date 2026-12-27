#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compile the unmodified C sources with each target's own protocol.h.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
engine="$(cd "$here/../../.." && pwd)"
fixture="$here/fixtures/msg_io.txt"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
common=(-O1 -Wall -Wno-unused-function -DGLQUAKE -I"$engine/h2shared" -I"$engine/../common"
	"$here/gen_fixtures.c" "$engine/h2shared/msg_io.c" "$engine/h2shared/sizebuf.c")
cc -I"$engine/hexen2" "${common[@]}" -o "$out/h2"
cc -DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" \
	"${common[@]}" -o "$out/hw"
"$out/h2" >"$out/h2.txt"
"$out/hw" >"$out/hw.txt"
# The five additional functions start after the HexenWorld usercmd layout.
# Do not freeze a union if the two compilers disagree on any shared operation.
sed '/^layout /,$d' "$out/hw.txt" >"$out/shared.txt"
diff -u "$out/h2.txt" "$out/shared.txt"
case ${1:-} in
	--check) diff -u "$fixture" "$out/hw.txt"; echo 'msg_io fixture matches H2 and H2W' ;;
	'') mkdir -p "$here/fixtures"; cp "$out/hw.txt" "$fixture"; wc -lc "$fixture" ;;
	*) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
