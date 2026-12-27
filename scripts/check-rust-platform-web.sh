#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-platform-web.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/platform_web
if [[ -z ${WEB_RUST:-} ]]; then bash "$port/tests/gen_fixtures.sh" --check; fi
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/tests" | tee "$work/out"
for test in driver_replay manual_modes pointer_bounds; do
    grep -Fx "test $test ... ok" "$work/out"
done

