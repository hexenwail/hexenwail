#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=$PWD/engine/rust/cl_demo/tests
# Use the same outer frames and inner dialects as the protocol #904 tests.
PYTHONPATH=tools python3 -B - "$work" <<'PY'
from pathlib import Path
import sys
from test_protocol19 import PROTOCOLS, demo

root = Path(sys.argv[1])
movies = [(str(p), demo(p)) for p in PROTOCOLS]
movies += [('js19', demo(19, True, True)), ('js19deadline', demo(19, True, True, True))]
with (root / 'names').open('w') as names:
    for name, data in movies:
        (root / name).write_bytes(data)
        print(name, file=names)
PY
mapfile -t names < "$work/names"
for layout in gl web; do
    defs=(-DGLQUAKE -DH2W_INTEGRATED)
    if [[ $layout == web ]]; then defs=(-DWEBSOFT -DWEBQUAKE); fi
    flags=(-std=gnu11 -O2 -D_GNU_SOURCE -DDEMO_ORACLE "${defs[@]}" -ffunction-sections -fdata-sections
           -Iengine/hexen2 -Iengine/h2shared -Icommon)
    "${CC:-cc}" "${flags[@]}" -c engine/h2shared/quakefs.c -o "$work/fs.o"
    "${CC:-cc}" "${flags[@]}" -Wall -Wextra -Werror "$work/fs.o" \
        engine/h2shared/{common,msg_io,sizebuf}.c common/{qsnprint,strlcpy,strlcat}.c \
        "$src/gen_fixtures.c" "$src/session.c" engine/hexen2/cl_demo.c \
        -Wl,--gc-sections,--wrap=FS_OpenFileHandle,--wrap=FS_MakePath_BUF -lm -o "$work/$layout"
    (cd "$work" && "./$layout" "${names[@]}" > "$layout.txt")
done
diff -u "$work/gl.txt" "$work/web.txt"
file=$src/fixtures/demo.txt
case ${1:-} in
    --check) diff -u "$file" "$work/gl.txt" ;;
    '') mkdir -p "$src/fixtures"; cp "$work/gl.txt" "$file" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
