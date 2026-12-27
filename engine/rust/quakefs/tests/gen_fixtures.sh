#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/../.."
case "${1:-}" in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# FS_Init identifies a real installation by table count and CRC. A fixed
# symlink keeps Nix store hashes, PIDs and workspace paths out of the records.
demo=${QF_DEMO:-$(nix build ../..#demodata --no-link --print-out-paths)/share/hexenwail}
demo=$(realpath -e "$demo")
# Only the substrate: the archive must not contain the Rust filesystem.
for arm in client serveronly h2w; do
    case $arm in
        client) target=snd_mix ;;
        serveronly) target=h2ded_target ;;
        h2w) target=hwsv_target ;;
    esac
    cargo build --release --offline --target-dir "$work/target" \
        --features "zone,hashindex,cvar,cmd,info_str,sizebuf,byteorder,crc,strlcpy,strlcat,$target"
    mkdir "$work/$arm"
    ln -s "$demo" "$work/$arm/demo"
    bash "$here/native.sh" "$arm" "$work/$arm" "$work/target/release/libengine_rs.a"
    (cd "$work/$arm" && timeout 45 ./generate) >"$work/$arm.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "$here/fixtures/$arm.txt" "$work/$arm.txt"
    else
        mkdir -p "$here/fixtures"
        cp "$work/$arm.txt" "$here/fixtures/"
    fi
    wc -lc "$here/fixtures/$arm.txt"
done
