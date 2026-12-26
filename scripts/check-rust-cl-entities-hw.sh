#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features cl_entities_hw
cc -std=gnu11 -O2 -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -Iengine/hexen2 -Iengine/h2shared -Icommon engine/rust/cl_entities_hw/tests/diff.c \
    "$work/target/release/libengine_rs.a" "$gc" -lm -o "$work/entities"
"$work/entities"
