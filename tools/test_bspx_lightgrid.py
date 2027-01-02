#!/usr/bin/env python3
"""BSPX LIGHTGRID_OCTREE 3D model lightgrid (#1304 L4).

Verifies:
  1. Standalone parser + sampler C unit/ASan/UBSan/fuzz suite
     (engine/tests/bspx_lightgrid_test.c): valid single-leaf and multi-node
     octrees, misaligned numstyles byte, trilinear interpolation with missing
     (0xff) corner renormalization, valid dark (stylecount==0) vs missing
     (0xff), animated multi-style scaling, zero-weight / out-of-bounds / NaN
     fallback, malformed lump rejection before allocation, cycle termination,
     and 2000 ASan exact-buffer fuzz mutations.
  2. Renderer integration against real gl_rlight.c (R_LightPointColor) and
     r_light.c (R_LightPoint):
     - r_lightgrid 1 samples lightgrid RGB while STILL updating lightspot to
       the real floor Z (for GL_DrawAliasShadow);
     - r_lightgrid 0, missing lightgrid, or zero-weight octree sample cleanly
       falls back to the floor lightmap;
     - software R_LightPoint samples the same octree, converts to luminance,
       clamps to r_refdef.ambientlight, and falls back when disabled/missing.
  3. Structural wiring pins (qmodel_t layout tail in gl_model.h & model.h,
     r_lightgrid archived cvar parity, Mod_LoadLightGrid wiring, extended.yml).
  4. Mutation testing against bspx_lightgrid.h, gl_rlight.c, r_light.c,
     gl_model.c, model.c, and cl_brush.h.

    python3 tools/test_bspx_lightgrid.py
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

LG_H = "engine/h2shared/bspx_lightgrid.h"
GL_MOD_H = "engine/h2shared/gl_model.h"
SW_MOD_H = "engine/h2shared/model.h"
CL_BRUSH_H = "engine/h2shared/cl_brush.h"
GL_MOD_C = "engine/h2shared/gl_model.c"
SW_MOD_C = "engine/h2shared/model.c"
GL_RLIGHT = "engine/h2shared/gl_rlight.c"
SW_RLIGHT = "engine/h2shared/r_light.c"
TEST_C = "engine/tests/bspx_lightgrid_test.c"
EXTENDED = ".github/workflows/extended.yml"

FILES = (LG_H, GL_MOD_H, SW_MOD_H, CL_BRUSH_H, GL_MOD_C, SW_MOD_C,
         GL_RLIGHT, SW_RLIGHT, TEST_C, EXTENDED)

ASAN_ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
SAN = ["-fsanitize=address,undefined,float-cast-overflow", "-fno-sanitize-recover=all"]


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text()


def expect(cond, msg):
    if not cond:
        raise Fail(msg)


def run(cmd, label, env=None):
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if r.returncode:
        raise Fail("%s:\n%s\n%s" % (label, r.stdout[-1500:], r.stderr[-2000:]))
    return r.stdout


def check_unit(cc, td, texts):
    d = Path(td) / "unit"
    d.mkdir(exist_ok=True)
    (d / "bspx_lightgrid.h").write_text(texts[LG_H])
    (d / "bspx_lightgrid_test.c").write_text(texts[TEST_C])
    exe = d / "bspx_lightgrid_test"
    run([cc, "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror"] + SAN +
        ["-I", str(d), "-o", str(exe), str(d / "bspx_lightgrid_test.c"), "-lm"],
        "does not build: bspx_lightgrid_test.c")
    out = run([str(exe)], "bspx_lightgrid_test.c", ASAN_ENV)
    expect("ok" in out, "bspx_lightgrid_test.c did not print ok:\n" + out)


GL_INTEGRATION = r"""
#include "../h2shared/gl_rlight.c"

client_state_t cl;
cvar_t r_fullbright;
int d_lightstylevalue[256];

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf (stderr, "GL FAIL %d: %s\n", __LINE__, msg); fails++; } } while (0)

static qmodel_t world;
static mnode_t node0, air = {.contents = CONTENTS_EMPTY};
static msurface_t floor_surf;
static mtexinfo_t tex = {.vecs = {{1, 0, 0, 0}, {0, 1, 0, 0}}};
static mplane_t floor_plane = {.normal = {0, 0, 1}, .type = PLANE_Z, .dist = 0.0f};
static byte floor_samples[2 * 2 * 3] = {
	10, 20, 30,  10, 20, 30,
	10, 20, 30,  10, 20, 30
};

static bspxlgleaf_t lg_leaf;
static bspxlgsamp_t lg_samps[8];
static bspxlightgrid_t lg_grid;

int main (void)
{
	lightcache_t cache;
	vec3_t p = {8.0f, 8.0f, 32.0f};
	vec3_t p_miss = {200.0f, 200.0f, 32.0f};
	float amb;
	int i;

	for (i = 0; i < 256; i++)
		d_lightstylevalue[i] = 256;

	node0.plane = &floor_plane;
	node0.children[0] = node0.children[1] = &air;
	node0.firstsurface = 0;
	node0.numsurfaces = 1;

	floor_surf.plane = &floor_plane;
	floor_surf.texinfo = &tex;
	floor_surf.texturemins[0] = 0;
	floor_surf.texturemins[1] = 0;
	floor_surf.extents[0] = 16;
	floor_surf.extents[1] = 16;
	floor_surf.samples = floor_samples;
	floor_surf.styles[0] = 0;
	floor_surf.styles[1] = 255;

	world.nodes = &node0;
	world.surfaces = &floor_surf;
	world.numsurfaces = 1;
	world.lightdata = floor_samples;
	cl.worldmodel = &world;

	/* 2x2x2 lightgrid at mins=(0,0,0), step=(16,16,32), bright orange (240, 120, 60) */
	for (i = 0; i < 8; i++)
	{
		lg_samps[i].style = 0;
		lg_samps[i].rgb[0] = 240;
		lg_samps[i].rgb[1] = 120;
		lg_samps[i].rgb[2] = 60;
	}
	lg_leaf.mins[0] = lg_leaf.mins[1] = lg_leaf.mins[2] = 0;
	lg_leaf.size[0] = lg_leaf.size[1] = lg_leaf.size[2] = 2;
	lg_leaf.numstyles = 1;
	lg_leaf.rgbvalues = lg_samps;

	lg_grid.mins[0] = lg_grid.mins[1] = lg_grid.mins[2] = 0.0f;
	lg_grid.gridscale[0] = 1.0f / 16.0f;
	lg_grid.gridscale[1] = 1.0f / 16.0f;
	lg_grid.gridscale[2] = 1.0f / 32.0f;
	lg_grid.count[0] = lg_grid.count[1] = lg_grid.count[2] = 2;
	lg_grid.rootnode = BSPX_LGNODE_LEAF | 0u;
	lg_grid.numnodes = 0;
	lg_grid.numleafs = 1;
	lg_grid.nodes = NULL;
	lg_grid.leafs = &lg_leaf;

	world.lightgrid = &lg_grid;
	r_lightgrid.integer = 1;

	/* 1. Lightgrid active: returns lightgrid RGB AND updates lightspot to real floor Z=0 */
	memset (&cache, 0, sizeof(cache));
	lightspot[0] = lightspot[1] = lightspot[2] = 999.0f;
	amb = R_LightPointColor (p, &cache);
	CHECK (fabsf (lightcolor[0] - 240.0f) < 0.1f &&
	       fabsf (lightcolor[1] - 120.0f) < 0.1f &&
	       fabsf (lightcolor[2] - 60.0f) < 0.1f, "r_lightgrid 1 did not sample octree");
	CHECK (fabsf (amb - 140.0f) < 0.1f, "r_lightgrid 1 return average wrong");
	CHECK (fabsf (lightspot[2] - 0.0f) < 0.01f, "lightspot Z not updated to floor for shadows");

	/* 2. r_lightgrid 0 falls back to floor lightmap (10, 20, 30) */
	r_lightgrid.integer = 0;
	amb = R_LightPointColor (p, &cache);
	CHECK (fabsf (lightcolor[0] - 10.0f) < 0.1f &&
	       fabsf (lightcolor[1] - 20.0f) < 0.1f &&
	       fabsf (lightcolor[2] - 30.0f) < 0.1f, "r_lightgrid 0 did not fall back to floor lightmap");
	CHECK (fabsf (amb - 20.0f) < 0.1f, "r_lightgrid 0 return average wrong");

	/* 3. Outside lightgrid (weight 0) falls back to floor lightmap */
	r_lightgrid.integer = 1;
	floor_surf.extents[0] = 512;
	floor_surf.extents[1] = 512;
	/* keep sample offset 0 by putting p_miss at x=8, y=8, z=200 (above grid z=[0,32], > 1 cell past) */
	p_miss[0] = 8.0f; p_miss[1] = 8.0f; p_miss[2] = 200.0f;
	floor_surf.extents[0] = 16;
	floor_surf.extents[1] = 16;
	amb = R_LightPointColor (p_miss, NULL);
	CHECK (fabsf (lightcolor[0] - 10.0f) < 0.1f &&
	       fabsf (lightcolor[1] - 20.0f) < 0.1f &&
	       fabsf (lightcolor[2] - 30.0f) < 0.1f, "zero-weight octree sample did not fall back to floor");

	if (fails)
		return 1;
	printf ("ok\n");
	return 0;
}
"""

SW_INTEGRATION = r"""
#include "../h2shared/r_light.c"

client_state_t cl;
refdef_t r_refdef;
cvar_t r_dynamic;
cvar_t r_dlight_occlusion;
dlight_t cl_dlights[MAX_DLIGHTS];
int r_framecount;
int d_lightstylevalue[256];

void R_DlightVis_BeginFrame (void) {}
qboolean R_DlightVis_Surface (int lnum, msurface_t *surf) { (void)lnum; (void)surf; return true; }
void R_DlightMark_Shared (msurface_t *surf, int lnum, const entity_t *ent, int frame)
{ (void)surf; (void)lnum; (void)ent; (void)frame; }

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf (stderr, "SW FAIL %d: %s\n", __LINE__, msg); fails++; } } while (0)

static qmodel_t world;
static mnode_t node0, air = {.contents = CONTENTS_EMPTY};
static msurface_t floor_surf;
static mtexinfo_t tex = {.vecs = {{1, 0, 0, 0}, {0, 1, 0, 0}}};
static mplane_t floor_plane = {.normal = {0, 0, 1}, .type = PLANE_Z, .dist = 0.0f};
static byte floor_samples[4] = {20, 20, 20, 20};

static bspxlgleaf_t lg_leaf;
static bspxlgsamp_t lg_samps[8];
static bspxlightgrid_t lg_grid;

int main (void)
{
	vec3_t p = {8.0f, 8.0f, 16.0f};
	vec3_t p_miss = {8.0f, 8.0f, 200.0f};
	int val, i;

	for (i = 0; i < 256; i++)
		d_lightstylevalue[i] = 256;

	node0.plane = &floor_plane;
	node0.children[0] = node0.children[1] = &air;
	node0.firstsurface = 0;
	node0.numsurfaces = 1;

	floor_surf.plane = &floor_plane;
	floor_surf.texinfo = &tex;
	floor_surf.texturemins[0] = 0;
	floor_surf.texturemins[1] = 0;
	floor_surf.extents[0] = 16;
	floor_surf.extents[1] = 16;
	floor_surf.samples = floor_samples;
	floor_surf.styles[0] = 0;
	floor_surf.styles[1] = 255;

	world.nodes = &node0;
	world.surfaces = &floor_surf;
	world.numsurfaces = 1;
	world.lightdata = floor_samples;
	cl.worldmodel = &world;

	for (i = 0; i < 8; i++)
	{
		lg_samps[i].style = 0;
		lg_samps[i].rgb[0] = 180;
		lg_samps[i].rgb[1] = 120;
		lg_samps[i].rgb[2] = 60;
	}
	lg_leaf.mins[0] = lg_leaf.mins[1] = lg_leaf.mins[2] = 0;
	lg_leaf.size[0] = lg_leaf.size[1] = lg_leaf.size[2] = 2;
	lg_leaf.numstyles = 1;
	lg_leaf.rgbvalues = lg_samps;

	lg_grid.mins[0] = lg_grid.mins[1] = lg_grid.mins[2] = 0.0f;
	lg_grid.gridscale[0] = 1.0f / 16.0f;
	lg_grid.gridscale[1] = 1.0f / 16.0f;
	lg_grid.gridscale[2] = 1.0f / 32.0f;
	lg_grid.count[0] = lg_grid.count[1] = lg_grid.count[2] = 2;
	lg_grid.rootnode = BSPX_LGNODE_LEAF | 0u;
	lg_grid.numnodes = 0;
	lg_grid.numleafs = 1;
	lg_grid.nodes = NULL;
	lg_grid.leafs = &lg_leaf;

	world.lightgrid = &lg_grid;
	r_lightgrid.integer = 1;
	r_refdef.ambientlight = 0;

	/* 1. Lightgrid active: luminance = (180+120+60)/3 = 120 */
	val = R_LightPoint (p);
	CHECK (val == 120, "SW R_LightPoint did not return lightgrid luminance 120");

	/* 2. Ambient floor clamp honoured */
	r_refdef.ambientlight = 150;
	val = R_LightPoint (p);
	CHECK (val == 150, "SW R_LightPoint did not clamp to r_refdef.ambientlight");
	r_refdef.ambientlight = 0;

	/* 3. r_lightgrid 0 falls back to floor lightmap (20) */
	r_lightgrid.integer = 0;
	val = R_LightPoint (p);
	CHECK (val == 20, "SW r_lightgrid 0 did not fall back to floor lightmap");

	/* 4. Zero-weight octree sample falls back to floor lightmap (20) */
	r_lightgrid.integer = 1;
	val = R_LightPoint (p_miss);
	CHECK (val == 20, "SW zero-weight octree sample did not fall back to floor");

	if (fails)
		return 1;
	printf ("ok\n");
	return 0;
}
"""


def check_renderers(cc, td, texts):
    d = Path(td) / "renderers"
    if not d.exists():
        for sub in ("engine/h2shared", "engine/hexen2", "common"):
            shutil.copytree(ROOT / sub, d / sub)
        (d / "engine/tests").mkdir(parents=True)
    for rel in (LG_H, GL_MOD_H, SW_MOD_H, GL_RLIGHT, SW_RLIGHT):
        (d / rel).write_text(texts[rel])

    gl_src = d / "engine/tests/gl_lg_int.c"
    gl_exe = d / "gl_lg_int"
    gl_src.write_text(GL_INTEGRATION)
    run([cc, "-std=gnu11", "-O1", "-g", "-DGLQUAKE", "-DSDLQUAKE", "-DGL_DLSYM"] + SAN +
        ["-I", str(d / "engine/hexen2"), "-I", str(d / "engine/h2shared"), "-I", str(d / "common"),
         "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
         "-o", str(gl_exe), str(gl_src), "-lm"],
        "does not build: GL R_LightPointColor integration")
    out = run([str(gl_exe)], "GL R_LightPointColor integration", ASAN_ENV)
    expect("ok" in out, "GL integration failed:\n" + out)

    sw_src = d / "engine/tests/sw_lg_int.c"
    sw_exe = d / "sw_lg_int"
    sw_src.write_text(SW_INTEGRATION)
    run([cc, "-std=gnu11", "-O1", "-g", "-DWEBSOFT", "-DSDLQUAKE"] + SAN +
        ["-I", str(d / "engine/hexen2"), "-I", str(d / "engine/h2shared"), "-I", str(d / "common"),
         "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
         "-o", str(sw_exe), str(sw_src), "-lm"],
        "does not build: SW R_LightPoint integration")
    out = run([str(sw_exe)], "SW R_LightPoint integration", ASAN_ENV)
    expect("ok" in out, "SW integration failed:\n" + out)


def check_pins(texts):
    # qmodel_t Rust-pinned prefix preservation: lightgrid MUST be immediately before cache
    for rel in (GL_MOD_H, SW_MOD_H):
        t = texts[rel]
        m = re.search(r"const struct model_light_s \*light_profile;\s*"
                      r"struct bspxlightgrid_s \*lightgrid;[^\n]*\n\s*"
                      r"cache_user_t\s+cache;", t)
        expect(m is not None, "%s: lightgrid must sit right before cache_user_t cache" % rel)

    # Identical archived r_lightgrid cvar definition in GL and SW
    cvar_pat = r'cvar_t\s+r_lightgrid\s*=\s*\{\s*"r_lightgrid"\s*,\s*"1"\s*,\s*CVAR_ARCHIVE\s*\}\s*;'
    for rel in (GL_RLIGHT, SW_RLIGHT):
        expect(re.search(cvar_pat, texts[rel]) is not None,
               "%s: missing archived r_lightgrid default \"1\" definition" % rel)

    # Registration and loading in both GL and SW model loaders
    for rel in (GL_MOD_C, SW_MOD_C):
        t = texts[rel]
        expect('#include "bspx_lightgrid.h"' in t, "%s: missing bspx_lightgrid.h include" % rel)
        expect("Cvar_RegisterVariable (&r_lightgrid);" in t, "%s: r_lightgrid not registered in Mod_Init" % rel)
        expect("loadmodel->lightgrid = NULL;" in t, "%s: Mod_LoadLightGrid must clear loadmodel->lightgrid" % rel)
        expect('BSPX_FindLump (&mod_bspx, "LIGHTGRID_OCTREE", &size)' in t,
               "%s: Mod_LoadLightGrid does not query LIGHTGRID_OCTREE" % rel)
        expect("BSPX_LightGridParse (" in t, "%s: Mod_LoadLightGrid does not call BSPX_LightGridParse" % rel)

    # cl_brush.h invokes Mod_LoadLightGrid under LUMP_LIGHTING
    cb = texts[CL_BRUSH_H]
    expect(re.search(r"case LUMP_LIGHTING:.*?Mod_LoadLighting \(l\);.*?Mod_LoadLightGrid \(\);.*?break;",
                     cb, re.S) is not None,
           "%s: Mod_LoadLightGrid not wired in case LUMP_LIGHTING" % CL_BRUSH_H)

    # CI wiring
    expect("python3 tools/test_bspx_lightgrid.py" in texts[EXTENDED],
           "%s: missing test_bspx_lightgrid.py step" % EXTENDED)


def run_all(cc, td, texts, base=None):
    check_pins(texts)
    if base is None or texts[LG_H] != base[LG_H] or texts[TEST_C] != base[TEST_C]:
        check_unit(cc, td, texts)
    if base is None or any(texts[f] != base[f] for f in (LG_H, GL_MOD_H, SW_MOD_H, GL_RLIGHT, SW_RLIGHT)):
        check_renderers(cc, td, texts)


MUTANTS = [
    (LG_H, "parse: accept negative step",
     "if (!isfinite (step[j]) || step[j] <= 0.0f)\n\t\t\treturn NULL;\n\t\tgridscale[j] = 1.0f / step[j];\n\t\tif (!isfinite (gridscale[j]) || gridscale[j] <= 0.0f)",
     "if (!isfinite (step[j]) || step[j] == 0.0f)\n\t\t\treturn NULL;\n\t\tgridscale[j] = 1.0f / step[j];\n\t\tif (!isfinite (gridscale[j]))"),
    (LG_H, "parse: accept non-positive gridsize", "if (gridsize[j] <= 0)", "if (0)"),
    (LG_H, "parse: accept trailing bytes", "if (ctx.error || ctx.ofs != ctx.size)", "if (ctx.error)"),
    (LG_H, "parse: off-by-one leaf ref check",
     "return (ref & ~BSPX_LGNODE_LEAF) < numleafs;",
     "return (ref & ~BSPX_LGNODE_LEAF) <= numleafs;"),
    (LG_H, "parse: accept self-loop node", "if (!(ch & (BSPX_LGNODE_LEAF | BSPX_LGNODE_MISSING)) && ch == i)", "if (0)"),
    (LG_H, "parse: accept leaf past gridsize",
     "if ((uint64_t)(uint32_t)lmins[j] + (uint64_t)(uint32_t)lsize[j] >",
     "if (0 && (uint64_t)(uint32_t)lmins[j] + (uint64_t)(uint32_t)lsize[j] >"),
    (LG_H, "parse: treat dark stylecount==0 as missing",
     "samp[0].style = 0;", "samp[0].style = 0xffu;"),
    (LG_H, "sample: swap X and Z child bits",
     "((ux >= n->mid[0]) << 2) |\n\t\t\t\t((uy >= n->mid[1]) << 1) |\n\t\t\t\t((uz >= n->mid[2]) << 0)",
     "((uz >= n->mid[2]) << 2) |\n\t\t\t\t((uy >= n->mid[1]) << 1) |\n\t\t\t\t((ux >= n->mid[0]) << 0)"),
    (LG_H, "sample: square weight like upstream FTEQW bug", "total_w += w;", "total_w += w * w;"),
    (LG_H, "sample: do not renormalize missing corners",
     "out_rgb[0] = accum[0] / total_w;", "out_rgb[0] = accum[0];"),
    (LG_H, "sample: ignore lightstyle scaling",
     "float scale = (float)stylevalues[st] * (1.0f / 256.0f);",
     "float scale = (stylevalues[st] >= 0) ? 1.0f : 1.0f;"),
    (LG_H, "sample: allow g == (float)INT32_MAX float-cast overflow",
     "if (!isfinite (g) || g <= -1.0f || g >= (float)grid->count[i])",
     "if (!isfinite (g) || g <= -1.0f || g > (float)grid->count[i])"),
    (GL_RLIGHT, "gl: ignore r_lightgrid cvar",
     "if (cl.worldmodel->lightgrid && r_lightgrid.integer &&",
     "if (cl.worldmodel->lightgrid &&"),
    (GL_RLIGHT, "gl: skip lightgrid entirely",
     "if (cl.worldmodel->lightgrid && r_lightgrid.integer &&",
     "if (0 && cl.worldmodel->lightgrid && r_lightgrid.integer &&"),
    (SW_RLIGHT, "sw: ignore r_lightgrid cvar",
     "if (cl.worldmodel->lightgrid && r_lightgrid.integer &&",
     "if (cl.worldmodel->lightgrid &&"),
    (SW_RLIGHT, "sw: drop ambientlight clamp",
     "if (r < r_refdef.ambientlight)\n\t\t\tr = r_refdef.ambientlight;\n\t\treturn r;",
     "return r;"),
    (GL_MOD_C, "gl_model: forget to clear lightgrid", "loadmodel->lightgrid = NULL;", ""),
    (SW_MOD_C, "model: forget to register r_lightgrid", "Cvar_RegisterVariable (&r_lightgrid);", ""),
    (CL_BRUSH_H, "cl_brush: drop Mod_LoadLightGrid call", "Mod_LoadLightGrid ();", ""),
]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: read(f) for f in FILES}
    quick = "--quick" in sys.argv
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cc, td, base)
        except Fail as f:
            sys.exit("FAIL: BSPX LIGHTGRID_OCTREE (#1304 L4):\n" + str(f))
        blind = []
        for rel, name, old, new in ([] if quick else MUTANTS):
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1"
                         % (name, base[rel].count(old), rel))
            texts = dict(base)
            texts[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, td, texts, base)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught:\n  " + "\n  ".join(blind))
    print("PASS BSPX LIGHTGRID_OCTREE (#1304 L4): parser/sampler ASan+UBSan+2000-fuzz, "
          "GL R_LightPointColor (preserving lightspot), SW R_LightPoint, wiring pins; "
          "%d mutants caught" % (0 if quick else len(MUTANTS)))


if __name__ == "__main__":
    main()
