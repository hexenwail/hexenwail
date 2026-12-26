#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -O2 -Werror -ffunction-sections -fdata-sections -Icommon -Iengine/h2shared -I"$work")
fixtures=engine/rust/render_state/tests/fixtures
publish() {
    if [[ $mode == --check ]];then diff -u "$fixtures/$1" "$work/$1";
    else cp "$work/$1" "$fixtures/$1";fi
}
mode=${1:-}
case $mode in
    --check) ;;
    '') mkdir -p "$fixtures" ;;
    *) exit 2 ;;
esac
for tier in gl gles gpu; do
    case $tier in
        gl) defs=() ;;
        gles) defs=(-DUSE_GLES) ;;
        gpu) defs=(-DUSE_SDL_GPU) ;;
    esac
    cc "${flags[@]}" "${defs[@]}" -DORIGINAL tools/render_state/backend.c -o "$work/original"
    "$work/original" > "$work/log"
    cksum < "$work/log" > "$work/$tier.calls"
    publish "$tier.calls"
    if [[ $tier != gpu ]];then
        # Snapshots 5,7,...,515 immediately follow each repeated bind.
        awk '$1=="state" && ++n>=5 && n<=515 && n%2 {print $2,$7,$8,$9,$12,$13,$14,$(NF-2),$(NF-1)}' \
            "$work/log" > "$work/$tier.txt"
        publish "$tier.txt"
    fi
done
for renderer in native websoft; do
    defs=()
    if [[ $renderer == websoft ]]; then defs=(-DWEBSOFT); fi
    cc "${flags[@]}" "${defs[@]}" tools/render_state/record.c -o "$work/alpha"
    "$work/alpha" > "$work/$renderer.txt"
    publish "$renderer.txt"
done
