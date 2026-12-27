#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-client.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
port=engine/rust/pr_client
bash "$port/tests/gen_fixtures.sh" --check
for renderer in gl soft; do
    trace=$port/tests/fixtures/$renderer.txt
    [[ $(grep -c '^image ' "$trace") -ge 11 && $(grep -c '^#' "$trace") -ge 61 ]]
done
log=$(mktemp)
trap 'rm -f "$log"' EXIT
cargo test --offline --release --manifest-path "$port/Cargo.toml" | tee "$log"
for test in client_replay entry_matrix; do
    grep -Fxq "test $test ... ok" "$log"
done
