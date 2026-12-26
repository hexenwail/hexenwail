#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Build the native session adapter. Only the generator links quakefs.c.
set -euo pipefail
root=$(cd "$(dirname "$0")/../../../.." && pwd)
cd "$2"
flags=(-O1 -ffunction-sections -I"$root/common" -I"$root/engine/h2shared")
case "$1" in
    client) flags+=(-DGLQUAKE -DH2W_INTEGRATED -I"$root/engine/hexen2") ;;
    serveronly) flags+=(-DSERVERONLY -I"$root/engine/hexen2") ;;
    h2w) flags+=(-DH2W -DSERVERONLY -I"$root/engine/hexenworld/server" -I"$root/engine/hexenworld/shared") ;;
    *) exit 2 ;;
esac
rust=$root/engine/rust
sources=("$rust"/quakefs/tests/{session,compat}.c "$rust"/{cmd_target,zone_target,quakefs_target}.c
         "$root"/common/{qsnprint,q_endian}.c "$root/engine/h2shared/miniz.c")
wrap=('-Wl,--wrap=opendir,--wrap=time,--wrap=stat,--wrap=readdir,--wrap=Cmd_StartupScript')
if [[ $# == 3 ]]; then
    # The original defines the path formatters itself. Take only the batch
    # bookkeeping from the shim; discard its unused path and cache functions.
    cc "${flags[@]}" -DFS_MakePath_VA=unused_va -DFS_MakePath_VABUF=unused_vabuf \
        -c "$rust/quakefs_variadic.c" -o batch.o
    cc "${flags[@]}" -DGENERATE -Wl,--gc-sections "${wrap[@]}" -o generate \
        "$rust/quakefs/tests/gen_fixtures.c" "$root/engine/h2shared/quakefs.c" \
        "${sources[@]}" batch.o "$3" -lm
else
    sources+=("$rust"/quakefs_{variadic,store}.c)
    cc "${flags[@]}" -MMD -c "${sources[@]}"
    for src in "${sources[@]}"; do
        base=${src##*/}
        echo "cargo:rustc-link-arg-tests=$PWD/${base%.c}.o"
    done
    echo "cargo:rustc-link-arg-tests=${wrap[0]}"
    # Track included engine headers as well as the ten C translation units.
    awk '{for(i=1;i<=NF;i++) if ($i ~ /^\//) print "cargo:rerun-if-changed=" $i}' ./*.d | sort -u
fi
