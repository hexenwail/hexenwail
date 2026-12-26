#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced at the repository root. Each executable links just one driver.
record_targets() {
    local out=$1 target driver
    local -a defs
    shift
    for target in gl gles software websoft; do
        case $target in
            gl) defs=(-DGLQUAKE -DUSE_SDL_GPU) ;;
            gles) defs=(-DGLQUAKE -DUSE_GLES -D__EMSCRIPTEN__) ;;
            software) defs=() ;;
            websoft) defs=(-DWEBSOFT -DWEBQUAKE -D__EMSCRIPTEN__) ;;
        esac
        for driver in view screen; do
            cc -std=gnu11 -O2 -Wall -Wextra -Werror "${defs[@]}" \
                "engine/rust/render_frame/tests/$driver.c" "$@" -lm -o "$out/frame"
            # Preserve even the line breaks from Con_Printf, but keep each
            # frame on a single line so a mismatch identifies the case.
            "$out/frame" | awk '/^[0-9]+:/ && NR > 1 {print ""}
                !/^[0-9]+:/ {printf "\\n"} {printf "%s", $0} END {print ""}' \
                > "$out/$target-$driver.txt"
        done
    done
    # The two software configurations share answers, not binaries.
    for driver in view screen; do
        diff -u "$out/software-$driver.txt" "$out/websoft-$driver.txt"
    done
}
