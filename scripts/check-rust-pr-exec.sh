#!/usr/bin/env bash
# VM fixture replay. nix develop .#rust-harness -c bash scripts/check-rust-pr-exec.sh [--images|--bench]
# --images runs all five bundled images. To reuse a build (also enables the fexp
# benchmark with --bench), set VM_GAMECODE=$(nix build .#gamecode --no-link --print-out-paths)/share/hexenwail
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [[ ${1:-} == --images ]]; then
    if [[ -z ${VM_GAMECODE:-} ]]; then
        gamecode=$(nix build .#gamecode --no-link --print-out-paths)
        export VM_GAMECODE="$gamecode/share/hexenwail"
    fi
    shift
fi
tests=engine/rust/pr_exec/tests
if [[ ${VM_MUTATION:-0} != 1 && ${1:-} != --bench ]]; then
    bash "$tests/gen_fixtures.sh" --check
fi
bash "$tests/build.sh" replay "$work" "$@"
if [[ ${1:-} == --bench ]]; then
    for target in h2 hw; do "$work/$target" --bench > "$work/$target.bench"; grep -Ev '^(flow|ops|random|entity|frame) ' "$work/$target.bench"; done
else
    VM_BIN=$work cargo test --release --offline --manifest-path "$tests/../Cargo.toml" \
        --target-dir "$work/replay" --test replay -- --nocapture
fi

