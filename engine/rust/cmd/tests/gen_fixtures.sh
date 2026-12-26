#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [[ $# -gt 1 || ${1:-} != '' && $1 != --check ]]; then
    echo "usage: $0 [--check]" >&2
    exit 2
fi
# Supply only the command layer's dependencies, never the Rust command port.
cargo build --release --offline --manifest-path "$here/../../Cargo.toml" \
    --target-dir "$work/deps" --features zone,sizebuf,msg_io,host_save,strlcpy,strlcat
GEN_LIB="$work/deps/release/libengine_rs.a" bash "$here/build_native.sh" "$work"
if [[ ${1:-} == --check ]]; then
    for arm in client nosound h2ded hwsv; do
        diff -u "$here/fixtures/$arm.txt" "$work/$arm.txt"
    done
else
    mkdir -p "$here/fixtures"
    cp "$work"/*.txt "$here/fixtures/"
fi
