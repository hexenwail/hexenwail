#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# nix develop -c bash scripts/check-rust-platform-loader.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tests=engine/rust/platform_loader/tests
fixtures=$tests/fixtures
bash "$tests/gen_fixtures.sh" --check
grep -v '^probe ' "$fixtures/platform_vulkan.txt" > "$work/desktop.txt"
for feature in platform_loader platform_vulkan; do
    cargo test --release --offline --manifest-path "$tests/../Cargo.toml" \
        --features "$feature" | tee "$work/results"
    for test in gl version_threshold explicit_paths; do
        grep -Fqx "test replay::$test ... ok" "$work/results"
    done
    if [[ $feature == platform_vulkan ]]; then
        grep -Fqx 'test replay::vulkan ... ok' "$work/results"
    fi

    # Also exercise the shipping staticlib at the native video/renderer boundary.
    cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/target" --features "$feature"
    bash "$tests/native.sh" archive "$feature" "$work"
    if [[ $feature == platform_vulkan ]]; then
        diff -u "$fixtures/platform_vulkan.txt" "$work/platform_vulkan.txt"
        diff -u "$fixtures/vk.txt" "$work/vk.txt"
    else
        diff -u "$work/desktop.txt" "$work/platform_loader.txt"
    fi
    echo "PASS: $feature release replay and engine archive match frozen loader records"
done
