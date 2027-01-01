#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
link=-Wl,--gc-sections
if [[ $(uname -s) == Darwin ]]; then link=-Wl,-dead_strip; fi
for renderer in GLQUAKE WEBSOFT; do
    features=cl_entities,cl_parse_h2,cl_hw_serverdata
    impact_features=engine_storage
    if [[ $renderer == WEBSOFT ]]; then
        features+=,platform_web_soft
        impact_features+=,platform_web_soft
    fi
    echo "$renderer: Hexen II impacts"
    cargo test --quiet --release --offline --manifest-path engine/rust/cl_parse_h2/Cargo.toml \
        --target-dir "$work" --test impacts --features "$impact_features"
    echo "$renderer: HexenWorld temp entities"
    cargo build --quiet --release --offline --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work" --features "$features"
    cc -Wall -Wextra -Werror "-D$renderer" -o "$work/hw_tent_test" scripts/hw_tent_test.c \
        "$work/release/libengine_rs.a" "$link" -lm
    "$work/hw_tent_test"
done
