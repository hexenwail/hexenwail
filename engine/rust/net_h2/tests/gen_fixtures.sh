#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case ${1:-} in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac
flags=(-std=gnu11 -O1 -D_GNU_SOURCE=1 -DGENERATE -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common")
if [[ -n ${CPPFLAGS:-} ]]; then
    # FreeBSD: CPPFLAGS=-I/usr/local/include for GL/gl.h
    read -r -a extra <<<"$CPPFLAGS"
    flags+=("${extra[@]}")
fi
sources=("$here/observer.c" "$engine/hexen2"/net_{bsd,udp}.c)
"${CC:-cc}" -DGLQUAKE "${flags[@]}" "${sources[@]}" "$engine/hexen2/net_loop.c" -lm -o "$work/client"
"${CC:-cc}" -DSERVERONLY -I"$engine/hexen2/server" "${flags[@]}" "${sources[@]}" -lm -o "$work/dedicated"
for name in tables loopback udp init dedicated; do
    exe=client
    if [[ $name == dedicated ]]; then exe=dedicated; fi
    "$work/$exe" "$name" >"$work/$name.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$here/fixtures/$name.txt" "$work/$name.txt"
    else
        mkdir -p "$here/fixtures"
        cp "$work/$name.txt" "$here/fixtures/"
    fi
done
