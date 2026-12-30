#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work" --features cl_entities,cl_parse_h2
link=-Wl,--gc-sections
if [[ $(uname -s) == Darwin ]]; then link=-Wl,-dead_strip; fi
cc -Wall -Wextra -Werror -o "$work/hw_tent_test" scripts/hw_tent_test.c \
    "$work/release/libengine_rs.a" "$link" -lm
"$work/hw_tent_test"
