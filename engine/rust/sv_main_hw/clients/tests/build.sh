#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared target flags. Only the generator links the original of the slice.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
refs=$(cd "$here/../../tests" && pwd)
crate=$(cd "$here/../../.." && pwd)
engine=$(dirname "$crate")
common=$engine/../common
part=$1
mode=$2
out=${OUT:?}/$part-${mode/relink/replay}
mkdir -p "$out"
[[ ${VARIANT:-hw} == hw ]] || exit 2
flags=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" -I"$engine/h2shared"
       -I"$common" -I"$crate" -Wall -Wno-comment -Wno-unused-function)
server=(-DH2W -DSERVERONLY)
link=("-Wl,--gc-sections" "-Wl,--wrap=fclose")
case $part in
    h4a)
        symbol=SV_DropClient
        subject='SV_(Try)?(DropClient|CheckTimeouts|GetConsoleCommands|CheckVars)|timeout|zombietime|password|spectator_password'
        ;;
    h4b) symbol=SVC_DirectConnect; subject='SVC_(Try)?DirectConnect' ;;
    h4c) symbol=SV_Frame; subject='SV_(Try)?Frame'; link+=("-Wl,--wrap=rand") ;;
    *) exit 2 ;;
esac
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then server+=(-DVM_CALLBACKS); fi
objects=()
case $mode in
    opt|cov)
        fixture=$refs/sv_main_hw_$part.c
        ieee=(-O2)
        if [[ $mode == cov ]]; then
            ieee=(-O0 -g --coverage)
            link+=(--coverage)
        fi
        for prefix in c_ f_; do
            opts=("${ieee[@]}")
            if [[ $prefix == f_ ]]; then opts=(-O2 -ffast-math); fi
            obj=$out/${prefix}ref_$part.o
            cc "${flags[@]}" "${server[@]}" "${opts[@]}" -DREF_PREFIX="$prefix" \
                -D"$symbol=$prefix$symbol" -DSV_FIXTURE="\"$fixture\"" \
                -c "$refs/c_ref_$part.c" -o "$obj"
            objects+=("$obj")
        done
        server+=(-DGENERATE)
        ;;
    replay|relink) ;;
    *) exit 2 ;;
esac
if [[ $mode != relink ]]; then
    cc "${flags[@]}" "${server[@]}" -O2 -fdata-sections -c "$crate/sv_main_hw_target.c" -o "$out/target.o"
    cc "${flags[@]}" -O2 -c "$common/qsnprint.c" -o "$out/qsnprint.o"
    cc "${flags[@]}" "${server[@]}" -O2 -c "$here/$part.c" -o "$out/probe.o"
fi
cc -o "$out/probe" "$out/probe.o" "${objects[@]}" "$out/target.o" "$out/qsnprint.o" \
    "${RUST_LIB:?}" -lm "${link[@]}"
# Earlier/later slices and message writers are shared dependencies; never
# let an archive pull in the implementation being audited, even indirectly.
if [[ $mode == opt || $mode == cov ]]; then
    symbols=$(nm -g --defined-only "$out/probe")
    if grep -Eq " [TBDR] ($subject)$" <<<"$symbols"; then
        echo "FAIL: generator linked production $part symbols" >&2
        exit 1
    fi
fi
