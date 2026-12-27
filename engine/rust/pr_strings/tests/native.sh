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
# The private VM tables and functions only. Keep the engine's own conditional
# intact: original bodies for the generator, adapters for the Cargo children.
sed -n '
    /^dprograms_t[[:space:]]*\*progs;/,/^static.*\*pr_globaldefs;/p
    /^#define[[:space:]]*MAX_FIELD_LEN/,/^static field_cache_t \*previous_field/p
    /^\/\* pr_strings.rs /i #ifdef PR_EXEC_LIVE
    /^\/\* pr_strings.rs /,/^#if !defined(H2W)/ { /^#if !defined(H2W)/!p; }
    /^eval_t \*GetEdictFieldValue(/,/^}/p
    /^#define[[:space:]]*PR_STRING_ALLOCSLOTS/,$p
' engine/h2shared/pr_edict.c > "$out/dictionary.inc"
sed -n '/^int q_strcasecmp(/,/^}/p' engine/h2shared/common.c >> "$out/dictionary.inc"
for target in listen h2ded hwsv; do
    case $target in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    "${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -ffunction-sections \
        -fdata-sections -Wl,--gc-sections -Icommon -Iengine/h2shared -Iengine/rust \
        "${flags[@]}" -I"$out" "$source_file" "${link[@]}" -o "$out/$target"
done
