#!/usr/bin/env bash
# #1667: nix develop .#rust-harness -c bash scripts/check-rust-pr-boundary.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/pr_boundary/tests
if [[ ${VM_MUTATION:-0} != 1 ]]; then bash "$src/gen_fixtures.sh" --check; fi
bash "$src/build.sh" replay "$work"
VM_BIN=$work cargo test --release --offline --manifest-path "$src/../Cargo.toml" \
    --target-dir "$work/replay" --test replay

