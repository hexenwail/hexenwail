#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-hw-movevars.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features sv_user_hw
cc -std=gnu11 -O2 -Wall -Werror -DH2W -DSERVERONLY \
    -Iengine/hexenworld/server -Iengine/hexenworld/shared -Iengine/h2shared -Icommon \
    engine/rust/pmove/tests/movevars.c engine/rust/pmove_target.c \
    "$work/target/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/snapshot"
"$work/snapshot"
