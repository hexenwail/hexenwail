#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/../../../.."
out=$1
source_file=$here/gen_fixtures.c
link=()
if [[ $# == 2 ]]; then
    source_file=$here/cases.c
    link=(-DPR_EXEC_LIVE "$2")
fi
for target in h2 hw; do
    if [[ $target == h2 ]]; then
        flags=(-Iengine/hexen2/server -Iengine/hexen2)
    else
        flags=(-DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared)
    fi
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -DSERVERONLY -DGLQUAKE "${flags[@]}" -Iengine/h2shared -Icommon \
        "$source_file" engine/h2shared/common.c common/qsnprint.c common/strlcpy.c \
        "${link[@]}" -Wl,--gc-sections -lm -o "$out/$target"
done
