#!/usr/bin/env python3
"""GPU lightstyles: animated light without a lightmap rebuild (GitHub #439).

Ironwail's design with same-UV layer textures: where clustered lighting
shades the world (its SSBO carries LightStyles[]) and the atlas is on, the
atlas holds each surface's first style RAW, three layer atlases at the same
UVs hold styles 2-4, every layer's alpha is that layer's style index (255:
none), and the world shader sums them weighted by LightStyles[], then applies
the CPU path's shift and clamp.

Held here:
  - CPU style changes rebuild the tile and dirty the atlas; GPU styles skip
    the lookup entirely, including the shared helper and GL world callback;
  - R_BuildLightMap's layer 0: first style only, at scale 256 and shift 8, no
    baked dlights, the style index in alpha;
  - the layer atlases are cleared to alpha 255 ("no style");
  - both world fragment shaders (engine/shaders, #450 W2) apply the sum
    after sampling and right before the clustered dlight add, desktop only
    (#ifndef GL_ES, where the ES tier has no SSBO), scale by u_lmstyles.y
    (WorldFrag) and scale the sum under 1 as a whole (lmstyles.inc, #1310);
  - the mode is settled once per frame after the cluster update, into the
    world frame record every world draw copies into WorldFrag;
  - the rebuild skips SURF_DRAWTILED only, so lit liquids are rebuilt too.

Measured on demo2 (NVIDIA, offscreen): at fixed style values (r_flatlightstyles
1 and 2) the GPU path matches the CPU one to RMSE 0.002-0.004 in the textured
view, also with gl_overbright 0, gl_coloredlight 0 and r_lightmap_bicubic 1;
with the lights animating, lightmap pages uploaded per frame drop from 2.00
to 0.00 at the same view.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def gles_desk_blocks(code, upto_else=True):
    """The body of every `#ifndef GL_ES` group, nested conditionals inside it
    included (#809's `#ifdef TEXEFF` sits in some): up to the group's own
    #else (when upto_else) or #endif, not the first one in the text."""
    out, lines, i = [], code.split("\n"), 0
    while i < len(lines):
        if re.match(r"\s*#\s*ifndef\s+GL_ES\b", lines[i]):
            depth, buf = 0, []
            i += 1
            while i < len(lines):
                ln = lines[i]
                if re.match(r"\s*#\s*if", ln):
                    depth += 1
                elif re.match(r"\s*#\s*endif\b", ln):
                    if depth == 0:
                        break
                    depth -= 1
                elif re.match(r"\s*#\s*else\b", ln) and depth == 0 and upto_else:
                    break
                buf.append(ln)
                i += 1
            out.append("\n".join(buf) + "\n")
        i += 1
    return out

ROOT = Path(__file__).resolve().parents[1]
rs = (ROOT / "engine/hexen2/gl_rsurf.c").read_text()
SH = ROOT / "engine/shaders"
errors = []


def rebuild_paths(builder_start, builder_end):
    """Lift the GL decisions into a data-free C test, without any drawing."""
    covered = [range(builder_start, builder_end)]

    def section(start, end, after=0):
        first = rs.index(start, after)
        last = rs.index(end, first)
        covered.append(range(first, last))
        return rs[first:last]

    brush = section("static void R_BrushPolyLightmap (", "\n}\n") + "\n}"
    batch = section("fa->polys->chain =", "\n}\n", rs.index("static void R_BatchEmitSurface ("))
    model = section("if (surf->polys)", "if (batch_count >= MAX_BMODEL_BATCH)",
                    rs.index("void R_DrawBrushModel ("))
    shared = section("static int R_TryLightmapRebuild (", "void R_BeginBrushBatch (")
    # A new check outside the exercised paths must get its own case. The
    # builder itself writes the cache, rather than testing whether it's stale.
    for match in re.finditer(r"->cached_light\s*\[", rs):
        if not any(match.start() in span for span in covered):
            line = rs.count("\n", 0, match.start()) + 1
            errors.append(f"uncovered lightstyle cache access at gl_rsurf.c:{line}")

    # Capture the callback argument supplied to VIS_GL, not just the effect
    # of calling it: the GPU world walk must not call into C per surface.
    vis = section("VIS_GL (", ";", rs.index("static void R_WalkWorld ("))
    return f"""
{brush}
static void batch_surface(msurface_t *fa) {{
    byte *base;
    int maps;
    {batch}
}}
static void brush_model(msurface_t *surf) {{
    {model}
}}
{shared}
#define VIS_GL(world, rebuild, covered, keep_stamps) (rebuild)
static void walk_world(msurface_t *surf) {{
    int (*rebuild)(msurface_t *) = {vis};
    assert(lm_gpu_styles ? rebuild == NULL : rebuild == R_TryLightmapRebuild);
    if (rebuild) assert(rebuild(surf));
}}
"""


PRELUDE = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
typedef unsigned char byte;
typedef bool qboolean;
enum { MAXLIGHTMAPS = 4, SURF_DRAWTILED = 0x20, GL_RGBA = 0x1908,
       BLOCK_WIDTH = 1, BLOCK_HEIGHT = 1, lightmap_bytes = 4 };
typedef struct poly { struct poly *chain; } glpoly_t;
typedef struct {
    glpoly_t *polys;
    byte styles[MAXLIGHTMAPS];
    int cached_light[MAXLIGHTMAPS], dlightframe, cached_dlight;
    int flags, lightmaptexturenum, light_s, light_t;
} msurface_t;
static glpoly_t *lightmap_polys[1];
static byte lightmaps[4];
static int r_framecount = 1, gl_lightmap_format = GL_RGBA;
static struct { int integer; } r_speeds;
static int rprof_chains_n_lmrebuilt;
static double rprof_cpu_chains_lmbuild;
static qboolean lm_gpu_styles;
static int values[256], reads, builds, dirty;
#define d_lightstylevalue (reads++, values)
#define R_BuildLightMap(s, base, stride) (builds++)
#define LM_ExpandDirtyRect(page, x, y, w, h) (dirty++)
#define Sys_Error(...) abort()
#define Sys_DoubleTime() (abort(), 0.0)
"""

CASES = r"""
int main(void) {
    static const struct {
        const char *name;
        void (*run)(msurface_t *);
    } paths[] = {
        {"brush poly", R_BrushPolyLightmap}, {"batch", batch_surface},
        {"brush model", brush_model}, {"lit water / instances", R_LightmapRebuildIfDirty},
        {"GL world", walk_world}
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
    for (int gpu = 0; gpu <= 1; gpu++)
    for (int changed = -1; changed < MAXLIGHTMAPS; changed++) {
        glpoly_t poly = {0};
        msurface_t face = {.polys = &poly, .styles = {3, 7, 11, 13}};
        for (int slot = 0; slot < MAXLIGHTMAPS; slot++)
            face.cached_light[slot] = values[face.styles[slot]] = 100 + slot;
        if (changed >= 0) values[face.styles[changed]]++;
        lm_gpu_styles = gpu;
        lightmap_polys[0] = NULL;
        reads = builds = dirty = 0;
        paths[i].run(&face);
        int expected = !gpu && changed >= 0;
        if ((gpu && reads) || builds != expected || dirty != expected) {
            fprintf(stderr, "%s: GPU=%d changed slot=%d: %d style reads, %d builds, %d dirty rects\n",
                    paths[i].name, gpu, changed, reads, builds, dirty);
            return 1;
        }
    }
    // A cached dlight also needs cleanup in the CPU walk, even without
    // style changes. The shared helper must bypass it in layered mode.
    for (int gpu = 0; gpu <= 1; gpu++) {
        glpoly_t poly = {0};
        msurface_t face = {.polys = &poly, .styles = {255}, .cached_dlight = 1};
        lm_gpu_styles = gpu;
        builds = dirty = 0;
        R_LightmapRebuildIfDirty(&face);
        assert(builds == !gpu && dirty == !gpu);
    }
    return 0;
}
"""

builder_start = rs.index("static void R_BuildLightMap (msurface_t *surf, byte *dest, int stride)")
builder_end = rs.index("\n}\n", builder_start)
blm = rs[builder_start:builder_end]
for need in ("const qboolean	layered = lm_gpu_styles;", "if (layered && surf->styles[0] != 255",
             "LM_BuildRawLayer (surf, 0, block, stride);\n\t\treturn;", "if (!layered && r_dynamic.integer",
             "const int lmshift = layered ? 8 : 7 + (gl_overbright.integer ? 1 : 0);"):
    if need not in blm:
        errors.append(f"R_BuildLightMap lacks: {need!r}")
if blm.count("dest[3] = lm_alpha;") != 2:
    errors.append("both lightmap writers must store the style index in alpha")

with tempfile.TemporaryDirectory() as td:
    exe = Path(td) / "lightstyles"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-x", "c", "-", "-o", exe],
                   input=PRELUDE + rebuild_paths(builder_start, builder_end) + CASES,
                   text=True, check=True)
    subprocess.run([exe], check=True)

# each layer is composed in client memory and uploaded whole (#340 P5b):
# cleared to "no style" before the surfaces are written in, once per layer
bsl = rs[rs.find("static qboolean LM_BuildStyleLayers (void)"):]
bsl = bsl[:bsl.find("\n}\n")]
if "layer[n + 3] = 255;" not in bsl or not (0 <= bsl.find("layer[n + 3] = 255;") < bsl.find("LM_BuildRawLayer")
                                             < bsl.find("R_TexImage2D (")):
    errors.append("the layer atlases must be cleared to alpha 255 (no style), then the surfaces written "
                  "in, then each uploaded")
if "R_TexSubImage2D" in bsl:
    errors.append("LM_BuildStyleLayers uploads per surface again -- some 17,000 copy regions into one "
                  "texture on a big map, which stalls a -gpu load under sync validation (#340 P5b)")
reb = rs[rs.find("static void LM_RebuildSurfaces (void)\n{"):] if "static void LM_RebuildSurfaces (void)\n{" in rs else ""
reb = reb[:reb.find("\n}\n")]
if "if (surf->flags & SURF_DRAWTILED)" not in reb or "SURF_DRAWTURB" in reb:
    errors.append("LM_RebuildSurfaces must skip SURF_DRAWTILED only (lit liquids have lightmaps)")

for frag in ("sworld_frag", "sworld_opaque_frag"):
    body = (SH / f"{frag}.glsl").read_text()
    desk = "".join(gles_desk_blocks(body, upto_else=False))
    for need in ('#include "lmstyles.inc"', "uniform sampler2D u_lmlayer1;", "uniform sampler2D u_lmlayer2;",
                 "uniform sampler2D u_lmlayer3;"):
        if need not in desk:
            errors.append(f"{frag}.glsl: {need} must sit under #ifndef GL_ES")
    # r_rtworld (#158) scales the summed lightmap between the two, and floors
    # it at the compiler's minlight when no light is clustered.  Under
    # r_rtworld with a material the add is ClusteredDlightMat (#158 slice 5),
    # behind a flag that holds only when the cluster ran: either way the
    # styles are summed in first, and nothing else comes between.
    if not re.search(r"#ifndef GL_ES\n(?:\s*/\*.*?\*/\n)?\s*if \(u_lmstyles\.x > 0\.5\) lm = LMStyles\(lm, lmuv\);\n"
                     r"(?:\s*/\*.*?\*/\n)?\s*if \(u_rtworld\.x > 0\.5\) lm\.rgb \*= u_rtworld\.y;\n"
                     r"(?:\s*/\*.*?\*/\n)?\s*bool rtORM = u_wfmaterial\.w > 0\.5;\n"
                     r"\s*bool rtmat = u_rtworld\.x > 0\.5 && u_dlight_scale > 0\.0 &&[^;]*;\n"
                     r"\s*vec3 rtspec = vec3\(0\.0\);\n"
                     r"\s*if \(rtmat\) lm\.rgb = ClusteredDlightMat\(lm\.rgb, v_eyepos,[^;]*\), rtspec\);\n"
                     r"\s*else if \(u_dlight_scale > 0\.0\) lm\.rgb = ClusteredDlight\(lm\.rgb, v_eyepos\);\n"
                     r"\s*else if \(u_rtworld\.x > 0\.5\) lm\.rgb = max\(lm\.rgb, u_rtmin\);\n#endif", body, re.S):
        errors.append(f"{frag}.glsl: the style sum must come right before the clustered dlight add, desktop only")
if not re.search(r"#define\s+u_lmstyles\s+u_wflmstyles\.xy\n", (SH / "world.inc").read_text()):
    errors.append("world.inc: u_lmstyles must be WorldFrag's u_wflmstyles.xy")
if ("    l *= u_lmstyles.y;\n    return vec4(l / max(1.0, max(l.r, max(l.g, l.b))), 1.0);\n"
        not in (SH / "lmstyles.inc").read_text()):
    errors.append("LMStyles must apply the CPU shift factor and scale the sum under 1 as a whole (#1310)")
fs = rs[rs.index("void R_LightStyles_FrameSetup (void)"):]
fs = fs[:fs.index("\n}\n")]
if "R_SetWorldLMStyles (lm_gpu_styles ? 1.0f : 0.0f, gl_overbright.integer ? 1.0f : 2.0f,\n\t\t\t    deluxe ? 1.0f : 0.0f);" not in fs:  # z: the deluxemap (#1304 L3)
    errors.append("R_LightStyles_FrameSetup must record the mode and the CPU shift factor for the world draws")

# The light grid / light styles order runs in check-rust-render-frame.sh.

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS GPU lightstyles: gating, layer encoding, shaders, per-frame setup (#439)")
