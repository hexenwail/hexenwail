#!/usr/bin/env python3
"""Data-free regression test for HexenWorld entity-alpha wire ordering.

Feed the linked client reader U_ALPHA and U_SOUND together and verify the
result survives software relinking and the renderer's alpha decisions.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(path, signature):
    text = (ROOT / path).read_text()
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


PRELUDE = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "brush_render_state.h"
#define true 1
#define false 0
#define DRF_TRANSLUCENT 128
#define ENTALPHA_DEFAULT 0
#define ENTALPHA_OPAQUE(a) ((uint8_t)((a)-1) >= 254)
#define ENTALPHA_DECODE(a) (((a)==ENTALPHA_DEFAULT)?1.0f:((float)(a)-1)/254.0f)
typedef struct { int drawflags; uint8_t alpha; } entity_t;
#define WEBSOFT
#define ENTALPHA_ZERO 1
enum { mod_brush, mod_alias, mod_sprite };
typedef struct { int type; } model_t;
typedef struct { int drawflags; uint8_t alpha; model_t *model; } relink_entity_t;
#include "cl_hw_entities.h"
#include "sizebuf.h"
sizebuf_t net_message;
extern void MSG_BeginReading(void);
extern int msg_readcount;
extern qboolean msg_badread;
'''

TEST = r'''
int main(void) {
    static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
    /* Entity 7, extension bytes, alpha, weapon sound, terminator. */
    static byte update[] = {7, 0x80, 0x80, 0x12, 0x80, 0x34, 0x12, 0, 0};
    int sequence = -1;
    baselines[7].alpha = 255;
    net_message.data = update;
    net_message.cursize = sizeof(update);
    MSG_BeginReading();
    assert(HWCL_ReadPacketEntities(entities, baselines, &sequence, 2, 0));
    assert(entities[7].alpha == 0x80 && sequence == 2);
    assert(!msg_badread && msg_readcount == sizeof(update));

    for (int type = mod_brush; type <= mod_sprite; type++) {
        model_t model = {type};
        relink_entity_t ent = {0, entities[7].alpha, &model};
        assert(publish_entity(&ent) && ent.drawflags == 0);
        ent.alpha = ENTALPHA_DEFAULT;
        assert(publish_entity(&ent) && ent.drawflags == 0);
        ent.drawflags = DRF_TRANSLUCENT;
        ent.alpha = 128;
        assert(publish_entity(&ent) && ent.drawflags == DRF_TRANSLUCENT);
        ent.alpha = ENTALPHA_ZERO;
        assert(publish_entity(&ent) == (type == mod_brush));
    }
    entity_t brush = {0, ENTALPHA_DEFAULT};
    brush_render_state_t state =
        R_BrushEntityRenderState(&brush, BRUSH_SURFACE_REGULAR, 1.0f);
    assert(!state.translucent);
    brush.drawflags = DRF_TRANSLUCENT;
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_REGULAR, 1.0f);
    assert(state.translucent);
    brush.drawflags = 0; brush.alpha = ENTALPHA_DEFAULT;
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_REGULAR, 0.4f);
    assert(state.translucent);
    assert(state.alpha == 0.4f);
    brush.alpha = 128;
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_REGULAR, 0.4f);
    assert(state.translucent);
    assert(state.alpha > 0.49f);
    assert(state.alpha < 0.51f);
    /* sworld_frag thresholds tex.a * entity alpha.  A solid texel must
     * survive and a below-cutoff texel must still be discarded. */
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_CUTOUT, 1.0f);
    assert(state.cutout);
    float fence_threshold = R_BrushFenceThreshold(&state);
    assert(state.alpha >= fence_threshold);
    assert(0.5f * state.alpha < fence_threshold);
    brush.alpha = ENTALPHA_DEFAULT;
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_CUTOUT, 1.0f);
    assert(R_BrushFenceThreshold(&state) > 0.665f);
    assert(R_BrushFenceThreshold(&state) < 0.667f);
    brush.alpha = 255;
    state = R_BrushEntityRenderState(&brush, BRUSH_SURFACE_REGULAR, 1.0f);
    assert(!state.translucent);
    puts("PASS: HW wire order and explicit brush alpha routing");
    return 0;
}
'''


def main():
    # sworld_frag is engine/shaders/sworld_frag.glsl since #450 W2.
    shader = (ROOT / "engine/shaders/sworld_frag.glsl").read_text()
    multiply = shader.index("    vec4 color = tex * lm * v_color;\n")
    discard = shader.index("    if (color.a < u_alpha_threshold) discard;\n", multiply)
    assert multiply < discard
    render_brush = function("engine/hexen2/gl_rsurf.c", "void R_RenderBrushPoly")
    assert "render_state = R_BrushEntityRenderState(e, surface_kind, default_alpha);" in render_brush
    cutout = render_brush.index("if (render_state.cutout)")
    cutout_end = render_brush.index("\n\t/* MLS_ABSLIGHT", cutout)
    cutout_route = render_brush[cutout:cutout_end]
    assert "GL_SetAlphaThreshold(R_BrushFenceThreshold(&render_state));" in cutout_route
    assert "R_SetAlphaToCoverage(!render_state.has_explicit_alpha);" in cutout_route

    # The software pixel test exercises both submission paths and the saved edge scan.
    edge_pass = function("engine/hexen2/r_main.c", "static void R_EdgeDrawing")
    assert edge_pass.index("R_DrawBEntitiesOnList ();") < edge_pass.rindex(
        "R_ScanEdges (Translucent);"
    )

    publish = """
extern int h2_cl_visible(int renderer, int kind, int alpha, int *draw);
static int publish_entity(relink_entity_t *ent) {
    return h2_cl_visible(1, ent->model->type, ent->alpha, &ent->drawflags);
}
"""
    source = PRELUDE + publish + function(
        "engine/hexen2/gl_rsurf.c", "brush_render_state_t R_BrushEntityRenderState"
    ) + function(
        "engine/hexen2/gl_rsurf.c", "static float R_BrushFenceThreshold"
    ) + TEST
    with tempfile.TemporaryDirectory(prefix="multiplayer-transparency-") as tmp:
        cfile = Path(tmp) / "wire.c"
        binary = Path(tmp) / "wire"
        cfile.write_text(source)
        subprocess.run(["cargo", "build", "--manifest-path", str(ROOT / "engine/rust/Cargo.toml"),
                        "--offline", "--release", "--features", "cl_entities,cl_entities_hw", "--target-dir", tmp], check=True)
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
            "-Werror", "-I" + str(ROOT / "engine/h2shared"), "-I" + str(ROOT / "engine/hexen2"),
            "-I" + str(ROOT / "common"), str(cfile), str(Path(tmp) / "release/libengine_rs.a"),
            "-Wl,--gc-sections", "-lm", "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
