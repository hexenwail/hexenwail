#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# #1735: nix develop .#rust-harness -c bash scripts/check-rust-cl-content.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CC=${CC:-cc}
port=engine/rust/cl_content
bash "$port/tests/gen_fixtures.sh" --check
for entry in core-gl:694 core-software:566 alias-gl:6 alias-software:6 brush-gl:9; do
    file=$port/tests/fixtures/${entry%:*}.txt
    if (( $(wc -l < "$file") < ${entry#*:} )); then
        echo "FAIL: truncated $file" >&2
        exit 1
    fi
done
cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" --test replay -- --nocapture --test-threads=1 | tee "$work/results"
for test in model_dispatch alias_renderers brush_renderers texture_abi reload_policy \
            mesh_envelope alias_intervals brush_sample_spans texture_palette_and_light; do
    grep -Fxq "test $test ... ok" "$work/results" || {
        echo "FAIL: missing cl_content replay $test" >&2
        exit 1
    }
done
