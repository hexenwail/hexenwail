#!/usr/bin/env python3
"""Load both software MDL formats and run the shared client light pass (#12).

A test starting with XF_TORCH_GLOW already set misses the broken menu switch:
the software loader never gave the client a torch. Use the real loader, map
restore, software R_GetPimpFlags and CL_RelinkEntities' dlight block. Only
memory management and the final dlight allocation need test storage.
"""
import os
from pathlib import Path
import subprocess
import tempfile

from test_modelpimp_nodlight import CL_MAIN, ROOT, block, cast_light


HARNESS = r'''
#include <assert.h>
#include "model.c"

int r_pixbytes = 1;
unsigned short d_8to16table[256];
client_state_t cl;
entity_t cl_entities[MAX_EDICTS];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
static dlight_t light;
static int lights;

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
dlight_t *CL_AllocDlight (int key) { lights++; return &light; }
static dlight_t *CL_AllocDlightAt (int key, const float *org) { abort(); }
'''

RELINK = r'''
static void relink (int enabled, int expected)
{
    int i = 1, pflags, nodlight;
    entity_t *ent = &cl_entities[i];
    float *pimp_gs;
    dlight_t *dl;
    gl_torch_dlight.integer = enabled;
    lights = 0;
    memset(&light, 0, sizeof(light));
''' + block(CL_MAIN.read_text()) + r'''
    if (lights != expected) {
        fprintf(stderr, "%s: switch %d, expected %d light(s), got %d\n",
                ent->model->name, enabled, expected, lights);
        exit(1);
    }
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
        newer.hdr.version = ALIAS_NEWVERSION;
        newer.hdr.numskins = newer.hdr.numtris = newer.hdr.numframes = 1;
        newer.hdr.skinwidth = newer.hdr.skinheight = 4;
        newer.hdr.numverts = newer.hdr.num_st_verts = 3;
        Mod_LoadAliasModelNew(mod, &newer);
    } else {
        old.hdr.version = ALIAS_VERSION_H2;
        old.hdr.numskins = old.hdr.numtris = old.hdr.numframes = 1;
        old.hdr.skinwidth = old.hdr.skinheight = 4;
        old.hdr.numverts = 3;
        Mod_LoadAliasModel(mod, &old);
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
        puts(raven ? "PASS: RAPO torch lights" : "PASS: IDPO torch lights");
    }
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "torch.c"
        exe = Path(tmp) / "torch"
        src.write_text(HARNESS + cast_light(CL_MAIN.read_text()) + RELINK)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-DWEBSOFT",
                        "-DWEBQUAKE", "-DNO_SPLASHES", "-Iengine/hexen2",
                        "-Iengine/h2shared", "-Icommon", "-ffunction-sections",
                        "-fdata-sections", "-Wl,--gc-sections", str(src),
                        "engine/hexen2/r_soft_web.c", "engine/h2shared/common.c",
                        "-o", str(exe)], check=True, cwd=ROOT)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
