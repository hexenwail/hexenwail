#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-entities.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
source engine/rust/cl_entities/tests/targets.sh
bash "$src/gen_fixtures.sh" --check "$work"
cargo test --release --offline --manifest-path "$src/../Cargo.toml" \
    --target-dir "$work/replay" | tee "$work/replay.log"
for test in relink_frames light_pool model_registry movement_windows alpha_modes reset_storage; do
    grep -Fxq "test $test ... ok" "$work/replay.log" || {
        echo "FAIL: missing cl_entities replay: $test" >&2
        exit 1
    }
done

cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features cl_entities,cl_inlude,hashindex,strlcpy,mathlib --target-dir "$work"
build_adapters "$work"
for renderer in gl gles software; do
    target "$renderer"
    cc "${flags[@]}" "${defs[@]}" engine/hexen2/cl_main.c engine/rust/cl_inlude/tests/driver.c \
        "$work/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/intermission-$renderer"
    "$work/intermission-$renderer"
    cc "$work/$renderer.o" "$work/release/libengine_rs.a" \
        -Wl,--gc-sections -lm -o "$work/$renderer"
    fixture=$src/fixtures/$renderer.txt
    "$work/$renderer" > "$work/$renderer.txt"
    diff -u "$fixture" "$work/$renderer.txt"
    floor=98
    if [[ $renderer == software ]]; then floor=94; fi
    if (( $(wc -l < "$fixture") < floor || $(grep -c '^frame ' "$fixture") < 75 )); then
        echo "FAIL: truncated $fixture" >&2
        exit 1
    fi
    echo "$renderer: production caller matches frozen relinks, lights and model registry"

    # Only the time budget uses the original executable. No timing sample
    # participates in fixture matching or mutation kills.
    within=0
    for trial in 1 2 3; do
        original=$("$work/$renderer-original" --benchmark)
        port=$("$work/$renderer" --benchmark)
        printf '%s trial %d: 1023 entities: C %.2f us, Rust %.2f us\n' "$renderer" "$trial" "$original" "$port"
        if awk -v c="$original" -v rs="$port" 'BEGIN { exit !(c > 0 && rs > 0 && rs <= 1.25*c) }'; then
            within=$((within + 1))
        fi
    done
    if ((within < 2)); then echo "FAIL: relink over 1.25x C budget" >&2; exit 1; fi
done

# Keep the camera's actual cvar and command registries separate from the
# relink harness, which owns its own chase_active and console state.
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features chase,strlcpy,sizebuf --target-dir "$work"
for renderer in gl gles software; do
    target "$renderer"
    cc "${flags[@]}" "${defs[@]}" engine/h2shared/common.c engine/rust/chase/tests/driver.c \
        "$work/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/chase-$renderer"
    "$work/chase-$renderer"
done
