#!/usr/bin/env python3
"""Load both software MDL formats and run the shared client light pass (#12, #941).

A test starting with XF_TORCH_GLOW already set misses the broken menu switch:
the software loader never gave the client a torch. Use the real loader, map
restore, software R_GetPimpFlags, CL_RelinkEntities' lights and GL's CPU
lightmap accumulator on an unlit wall. Count allocations before key reuse.
"""
import os
from pathlib import Path
import subprocess
import tempfile

from test_modelpimp_nodlight import CL_MAIN, ROOT, cast_light


client = CL_MAIN.read_text()
surface = (ROOT / "engine/hexen2/gl_rsurf.c").read_text()
wall_start = surface.index("static void R_AddDynamicLights (msurface_t *surf)")
wall = surface[wall_start:surface.index("\n}\n", wall_start) + 3]
# GL's BSPX lightmap geometry (#1304 L4) is not in the software msurface_t;
# the wall here is a vanilla face, which is a NULL one
wall = ("#define SURF_LMWIDTH(s) (((s)->extents[0] >> 4) + 1)\n"
        "#define SURF_LMHEIGHT(s) (((s)->extents[1] >> 4) + 1)\n"
        "typedef struct { int shift; int decoupled; float vecs[2][4]; float unitsper[2]; } msurflm_t;\n"
        + wall.replace("surf->lm", "((const msurflm_t *) 0)"))
helpers = client[client.index("static void CL_ProfileLight"):client.index("/*\n===============\nCL_PimpCastLight")]
start = client.index("qexlights = QuakeEffects_ClientLights", client.index("static void CL_RelinkEntities"))
lights = client[start:client.index("ent->forcelink = false;", start)]


HARNESS = r'''
#include <assert.h>
#ifdef __SSE2__
#include <emmintrin.h>
static struct { int integer; } r_simd = {1};
#endif
#include "model.c"
#include "r_dlightmark.h"
#include "texteff.h"
#include "quake_effects.h"

int r_pixbytes = 1;
unsigned short d_8to16table[256];
client_state_t cl;
entity_t cl_entities[MAX_EDICTS];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t cl_dlights[MAX_DLIGHTS];
#define light cl_dlights[0]
cvar_t r_dynamic, chase_active;
static cvar_t r_dlight_profiles;
static unsigned int blocklightscolor[17 * 3];
static int lights, trails;

/* A single relocatable model, with the same hunk-to-cache copy as in game. */
static int hunk[1024], mark;
int Hunk_LowMark (void) { return mark; }
void Hunk_FreeToLowMark (int pos) { mark = pos; }
void *Hunk_AllocName (int size, const char *name)
{
    int start = mark;
    mark += (size + 3) & ~3;
    assert(mark <= sizeof(hunk));
    return memset((byte *)hunk + start, 0, size);
}
void *Cache_Alloc (cache_user_t *cache, int size, const char *name)
{
    static int data[1024];
    assert(size <= sizeof(data));
    return cache->data = data;
}
void Sys_Error (const char *msg, ...) { fputs(msg, stderr); abort(); }
void AngleVectors (vec3_t a, vec3_t f, vec3_t r, vec3_t u) { abort(); }
dlight_t *CL_AllocDlight (int key)
{
    assert(key == 1);
    lights++;
    memset(&light, 0, sizeof(light));
    light.color[0] = light.color[1] = light.color[2] = light.color[3] = 1;
    return &light;
}
static dlight_t *CL_AllocDlightAt (int key, const float *org) { return CL_AllocDlight(key); }
void R_RocketTrail (vec3_t start, vec3_t end, int type) { ++trails; }
/* Hexen II's reading of effects 16 and 32: no Quake mode */
int FS_QuakeMode (void) { return 0; }
void R_DarkFieldParticles (entity_t *ent) { abort(); }
'''

RELINK = r'''
static void run_lights (int expected)
{
    int i = 1, pflags, nodlight, qexlights, effects;
    entity_t *ent = &cl_entities[i];
    float *pimp_gs;
    dlight_t *dl;
    const model_light_t *profile;
    vec3_t oldorg = {0};
    lights = trails = 0;
''' + lights + r'''
    if (lights != expected) {
        fprintf(stderr, "%s: switch %d, expected %d light(s), got %d\n",
                ent->model->name, gl_torch_dlight.integer, expected, lights);
        exit(1);
    }
}

static void relink (int enabled, int expected)
{
    entity_t *ent = &cl_entities[1];
    gl_torch_dlight.integer = enabled;
    run_lights(expected);
    if (expected) {
        assert(light.radius == 150 && light.origin[2] == ent->origin[2] + 8);
        assert(light.color[0] == 0.8f && light.color[1] == 0.4f && light.color[2] == 0.1f);
    }
}

static void check (int raven, const char *name, int expected)
{
    /* One skin, triangle and frame. All triangle indices and coordinates 0. */
    static struct { mdl_t hdr; byte body[128]; } old;
    static struct { newmdl_t hdr; byte body[128]; } newer;
    qmodel_t *mod = &mod_known[0];
    pimp_override_t *pimp = R_GetPimpOverride(1);
    mod_numknown = 1;
    cl_entities[1].model = mod;
    cl_entities[1].origin[2] = 32;
    strcpy(mod->name, name);
    gl_torch_dlight.integer = 0; /* loading with it off must not bake that in */
    if (raven) {
        newer.hdr.ident = RAPOLYHEADER;
        newer.hdr.version = ALIAS_NEWVERSION;
        newer.hdr.numskins = newer.hdr.numtris = newer.hdr.numframes = 1;
        newer.hdr.skinwidth = newer.hdr.skinheight = 4;
        newer.hdr.numverts = newer.hdr.num_st_verts = 3;
        Mod_LoadAliasModel(mod, &newer, sizeof(newer));
    } else {
        old.hdr.ident = IDPOLYHEADER;
        old.hdr.version = ALIAS_VERSION_H2;
        old.hdr.numskins = old.hdr.numtris = old.hdr.numframes = 1;
        old.hdr.skinwidth = old.hdr.skinheight = 4;
        old.hdr.numverts = 3;
        Mod_LoadAliasModel(mod, &old, sizeof(old));
    }
    relink(1, expected);
    relink(0, 0);
    pimp->active = true;
    pimp->ex_flags = XF_NO_DLIGHT;
    relink(1, 0);
    pimp->active = false;
    mod->ex_flags = XF_NO_DLIGHT;
    mod->glow_settings[COLOR_R] = 0;
    Mod_RestoreAliasModelDefaults();
    relink(1, expected);
}

/* Sample a strip along a neutral wall, 32 units from the light. The last
 * sample is past even the longest profile's cutoff. */
static void check_wall (float r, float g, float b)
{
    mplane_t plane = {0};
    mtexinfo_t tex = {0};
    msurface_t wall = {0};
    const float rgb[] = {r, g, b};
    plane.normal[2] = 1;
    tex.vecs[0][0] = tex.vecs[1][1] = 1;
    wall.plane = &plane;
    wall.texinfo = &tex;
    wall.extents[0] = 256;
    DLIGHTBIT_SET(wall.dlightbits, 0);
    memset(blocklightscolor, 0, sizeof(blocklightscolor));
    R_AddDynamicLights(&wall);
    for (int s = 0; s < 17; ++s) {
        int remaining = (int)light.radius - 32 - 16 * s;
        for (int c = 0; c < 3; ++c) {
            unsigned expected = remaining > 0 ? (unsigned)(remaining * (rgb[c] * 256)) : 0;
            assert(blocklightscolor[3*s + c] == expected);
        }
    }
}

static void check_profiles (int raven)
{
    static const struct {
        const char *model;
        int min, max;
        float r, g, b;
    } cases[] = {
        {"models/boss/star.mdl", 221, 250, 1, .15f, .05f},
        {"models/sucwp2p.mdl", 221, 250, .1f, .9f, .1f},
        {"models/ball.mdl", 221, 250, .2f, .1f, 1},
        {"models/scrbpbdy.mdl", 231, 250, .9f, .25f, 0},
        {"models/stsunsf3.mdl", 271, 280, 1, .4f, .05f},
        {"models/ballista.mdl", 125, 125, 1, .2f, .05f},
        {"models/i_gmana.mdl", 125, 125, 0, .8f, .3f},
        {"MODELS/I_BMANA.MDL", 125, 125, 0, .2f, .8f},
        {"models/star.mdl", 250, 250, 1, .5f, .4f},
        {"models/a_hboost.mdl", 130, 130, .6f, .1f, .7f},
        {"models/flaming.mdl", 120, 120, .9f, .35f, .05f},
        {"models/akarrow2.mdl", 221, 240, .2f, .15f, 1},
        {"models/boneshot.mdl", 201, 220, .8f, .2f, 0},
        {"models/akarrow.mdl", 211, 220, .9f, .25f, .15f},
        {"models/a_tome.mdl", 131, 150, .15f, .15f, .6f},
        {"models/cflmtrch.mdl", 101, 110, 1, .35f, .1f},
    };
    entity_t *ent = &cl_entities[1];
    pimp_override_t *pimp = R_GetPimpOverride(1);
    cl.time = 1.0;
    r_dlight_model_list.string = "";
    gl_coloredlight.integer = gl_extra_dynamic_lights.integer = r_dynamic.integer = 1;
    for (int k = 0; k < (int)(sizeof(cases)/sizeof(cases[0])); ++k) {
        r_dlight_profiles.integer = 0;
        check(raven, cases[k].model, k == 15);
        r_dlight_profiles.integer = 1;
        int lo = 1000, hi = 0;
        for (int j = 0; j < 512; ++j) {
            run_lights(1);
            if (light.radius < lo) lo = (int)light.radius;
            if (light.radius > hi) hi = (int)light.radius;
            assert(light.die == 1.01f && light.origin[2] == 32);
            check_wall(cases[k].r, cases[k].g, cases[k].b);
        }
        assert(lo == cases[k].min && hi == cases[k].max);
    }
    gl_torch_dlight.integer = 0;
    run_lights(0);
    gl_torch_dlight.integer = 1;
    check(raven, "models/stsunsf2.mdl", 0);
    check(raven, "models/shard2.mdl", 0);
    check(raven, "progs/i_bmana.mdl", 0);
    r_dlight_model_list.string = "models/a_tome.mdl";
    check(raven, "models/a_tome.mdl", 1);

    strcpy(ent->model->name, "models/i_btmana.mdl");
    Mod_SetAliasModelExtraFlags(ent->model);
    r_dynamic.integer = 0;
    run_lights(0);
    r_dynamic.integer = 1;
    gl_extra_dynamic_lights.integer = 0;
    run_lights(0);
    gl_extra_dynamic_lights.integer = 1;
    ent->effects = EF_NODRAW;
    run_lights(0);
    ent->effects = 0;
    ent->alpha = ENTALPHA_ZERO;
    run_lights(0);
    ent->alpha = ENTALPHA_DEFAULT;
    cl.viewentity = 1;
    run_lights(0);
    cl.viewentity = 0;
    gl_coloredlight.integer = 0;
    run_lights(1);
    check_wall(1, 1, 1);
    gl_coloredlight.integer = 1;
    ent->model->flags = EF_ROTATE;
    run_lights(1);
    assert(fabs(light.origin[2] - (32 + 16*sin(3))) < 0.0001);

    strcpy(ent->model->name, "models/fireball.mdl");
    Mod_SetAliasModelExtraFlags(ent->model);
    ent->model->flags = EF_FIREBALL;
    run_lights(1);
    assert(trails == 1 && light.radius >= 231);
    check_wall(.9f, .25f, 0);
    ent->effects = EF_LIGHT;
    run_lights(1);
    assert(trails == 1 && light.radius == 200);
    ent->effects = 0;
    pimp->active = true;
    pimp->ex_flags = XF_NO_DLIGHT;
    run_lights(0);
    assert(trails == 1);
    pimp->ex_flags = EF_ILLUMINATE;
    pimp->glow_settings[LIGHT_RADIUS] = 83;
    pimp->glow_settings[ORB_OFFSET_Z] = 7;
    run_lights(1);
    assert(trails == 1 && light.radius == 83 && light.origin[2] == 39);
    pimp->active = false;
    r_dlight_profiles.integer = 0;
    run_lights(1);
    assert(trails == 1 && light.radius >= 101 && light.radius <= 120);
    check_wall(.8f, .2f, .2f);
    puts("PASS: 16 profiles, wall falloff, gates, mapper overrides and native fallback");
}

int main (void)
{
    for (int raven = 0; raven <= 1; ++raven) {
        r_dlight_model_list.string = "";
        check(raven, "models/cflmtrch.mdl", 1);
        check(raven, "MODELS/RFLMTRCH.MDL", 1);
        check(raven, "models/castrch.mdl", 1);
        check(raven, "models/rometrch.mdl", 1);
        check(raven, "models/egtorch.mdl", 1);
        check(raven, "models/eflmtrch.mdl", 1);
        check(raven, "models/flame2.mdl", 1);
        check(raven, "models/lamp.mdl", 0);
        r_dlight_model_list.string = "models/prop.mdl,,MODELS/LAMP.MDL,models/i_bmana.mdl,models/fireball.mdl";
        check(raven, "models/lamp.mdl", 1);
        check(raven, "models/lamp.mdl2", 0);
        check(raven, "models/i_bmana.mdl", 0);
        check(raven, "models/fireball.mdl", 0);
        check_profiles(raven);
        puts(raven ? "PASS: RAPO torch lights" : "PASS: IDPO torch lights");
    }
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "torch.c"
        exe = Path(tmp) / "torch"
        src.write_text(HARNESS + helpers + cast_light(client) + wall + RELINK)
        subprocess.run(["cargo", "build", "--manifest-path", "engine/rust/Cargo.toml",
                        "--offline", "--release", "--features", "cl_content,cl_entities",
                        "--target-dir", tmp], check=True, cwd=ROOT)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-DWEBSOFT",
                        "-DWEBQUAKE", "-DNO_SPLASHES", "-Iengine/hexen2",
                        "-Iengine/h2shared", "-Icommon", "-ffunction-sections",
                        "-fdata-sections", "-Wl,--gc-sections", str(src),
                        "engine/hexen2/r_soft_web.c", "engine/h2shared/common.c",
                        "engine/h2shared/r_dlightmark.c", "engine/h2shared/texteff.c",
                        str(Path(tmp) / "release/libengine_rs.a"), "-lm",
                        "-o", str(exe)], check=True, cwd=ROOT)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
