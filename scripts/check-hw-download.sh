#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
link=-Wl,--gc-sections
if [[ $(uname -s) == Darwin ]]; then link=-Wl,-dead_strip; fi
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work" --features cl_hw_serverdata,cl_parse_h2
cc -Wall -Wextra -Werror -o "$work/hw_download_test" scripts/hw_download_test.c \
    "$work/release/libengine_rs.a" "$link" -lm
"$work/hw_download_test"
