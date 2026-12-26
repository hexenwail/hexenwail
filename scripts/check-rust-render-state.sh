#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-render-state.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tests=engine/rust/render_state/tests
bash "$tests/gen_fixtures.sh" --check
cargo test --release --offline --manifest-path "$tests/../Cargo.toml" | tee "$work/results"
for test in material_matrix pipeline_transitions binding_cache; do
    grep -Fxq "test $test ... ok" "$work/results"
done
cargo build --release --offline --quiet --manifest-path engine/rust/Cargo.toml \
    --features render_state --target-dir "$work"
lib=("$work/release/libengine_rs.a" '-Wl,--gc-sections' -lm)
flags=(-std=gnu11 -O2 -Werror -ffunction-sections -fdata-sections -Icommon -Iengine/h2shared -I"$work")

# Compile the production state setters with a recording API boundary. Omit
# unrelated viewport/clear, image-unit and streaming-ring code; the fixture
# supplies the GL types and the actual pipeline and texture headers.
sed -n '/^\/\* Every GL call/,/^void GL_SetPointSize/{ /^void GL_SetPointSize/!p; }; /^void GL_SetSampleShading/,$p' \
    engine/h2shared/gl_pipeline.c >"$work/pipeline.inc"
sed -n '/^typedef struct {/,/^void R_BindImageTexture/{ /^void R_BindImageTexture/!p; }; /^void R_ResetTextureBindings/,$p' \
    engine/h2shared/gl_texbind.c >"$work/texture.inc"
awk '/^typedef struct {/ { emit=1 } /^void GL_CreateParticleResources/ { emit=0 }
     /^void GL_ForgetBuffer / { emit=1 } /^void GL_ClearBufferBindings / { last=1 }
     emit { print } last && /^}/ { exit }' engine/h2shared/gl_buffer.c >"$work/buffer.inc"
for tier in gl gles gpu; do
    case $tier in
        gl) defs=() ;;
        gles) defs=(-DUSE_GLES) ;;
        gpu) defs=(-DUSE_SDL_GPU) ;;
    esac
    cc "${flags[@]}" "${defs[@]}" tools/render_state/backend.c "${lib[@]}" -o "$work/actual"
    "$work/actual" >"$work/rust.trace"
    cksum < "$work/rust.trace" > "$work/actual.calls"
    diff -u "$tests/fixtures/$tier.calls" "$work/actual.calls"
    echo "$tier: pipeline, texture and buffer calls match the recorded trace"
done
sed -n '/^static qboolean SH_AliasEligible (const entity_t \*e)$/,/^}/p' \
    engine/h2shared/gl_shadow.c >"$work/eligible.inc"
for renderer in native websoft; do
    defs=()
    if [[ $renderer == websoft ]]; then defs=(-DWEBSOFT); fi
    cc "${flags[@]}" "${defs[@]}" tools/render_state/alpha.c "${lib[@]}" -o "$work/alpha"
    echo "$renderer: checking eligibility and sort adapters"
    "$work/alpha"
done
cc "${flags[@]}" engine/tests/brush_render_state_test.c "${lib[@]}" -o "$work/brush"
"$work/brush"
