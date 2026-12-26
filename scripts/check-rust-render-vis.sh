#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-render-vis.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/render_vis
VIS_BENCH_DIR="$work" bash "$port/tests/gen_fixtures.sh" --check
cargo test --offline --release --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" | tee "$work/results"
for test in gl_and_gles_visibility websoft_visibility; do
    grep -Fxq "test $test ... ok" "$work/results"
done
[[ $(wc -l <"$port/tests/fixtures/gl.txt") -eq 170 ]]
[[ $(wc -l <"$port/tests/fixtures/websoft.txt") -eq 105 ]]

# Independently exercise the production archive through each native ABI. No
# visibility oracle is linked here. Only the CPU budgets use live C timings.
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features render_vis
lib=$work/rust/release/libengine_rs.a
flags=(-std=gnu11 -O3 -Wall -Wextra -Werror -ffp-contract=off -fno-strict-aliasing
       -ffunction-sections -fdata-sections -Icommon -Iengine/hexen2 -Iengine/h2shared)
for renderer in gl gles websoft; do
    case $renderer in
        gl) defs=(-DGLQUAKE -DGL_DLSYM) ;;
        gles) defs=(-DGLQUAKE -DUSE_GLES) ;;
        websoft) defs=(-DWEBSOFT -DWEBQUAKE) ;;
    esac
    "${CC:-cc}" "${flags[@]}" "${defs[@]}" "$port/tests/adapter.c" \
        engine/h2shared/mathlib.c "$lib" -Wl,--gc-sections -lm -o "$work/$renderer"
    "$work/$renderer" "$work/$renderer.rs-times" >"$work/$renderer.txt"
    fixture=$renderer
    if [[ $renderer == gles ]]; then fixture=gl; fi
    diff -u "$port/tests/fixtures/$fixture.txt" "$work/$renderer.txt"
    paste "$work/$renderer.c-times" "$work/$renderer.rs-times" | awk -v renderer="$renderer" '
        NF != 4 || $1 != $3 { exit 1 }
        {
            printf "%s: 256 leaves, %s ns/pass C/Rust: %.0f/%.0f\n", renderer, $1, $2, $4
            if ($2 > 0 && $4 > 0 && $4 <= 1.5 * $2) within[$1]++
        }
        END {
            if (NR != 6 || within["PVS"] < 2 || within["BSP"] < 2) {
                print "FAIL: expected two of three PVS and BSP timings within 1.5x C" > "/dev/stderr"
                exit 1
            }
        }'
done
