#!/usr/bin/env python3
"""vid_restart re-uploads every loaded brush model's textures (GitHub #430).

Two bugs, one cause -- the reload path was a second, thinner copy of the load:

  1. Mod_ReloadTextures reloaded only cl.worldmodel.  The server loads the
     map, and uploads its textures, before the client parses serverdata; a
     vid_restart in that window found cl.worldmodel NULL, skipped the world,
     and the cached model kept names from the dead context.  Mod_ForName then
     handed it to the client as loaded, and the level drew with whatever the
     new context had recycled those names to.
  2. The reload uploaded only the BSP's embedded miptex, so an installed
     replacement (an HD pack) reverted to the stock texture after any
     vid_restart, and the _norm / _gloss material maps kept dead names.

Held here: the selection loop, compiled out of gl_model.c and run against
stubs (world reloaded with cl.worldmodel NULL; inline "*N" submodels, which
share the world's texture_t array, skipped; standalone .bsp models reloaded;
unloaded slots and other model types skipped).

Measured on demo1, NVIDIA offscreen: vid_restart issued with the map command
drew red/black/white blocks before and the correct level after; with an
all-magenta replacement set, master reverted to the stock textures across a
restart and the fix keeps the replacements.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = (ROOT / "engine/h2shared/gl_model.c").read_text()
GLQUAKE = (ROOT / "engine/h2shared/glquake.h").read_text()


def function(signature):
    """The definition after `signature`, braces matched outside comments,
    strings and character literals (the fence checks compare against '{')."""
    if signature + "\n{" not in SRC:
        sys.exit(f"FAIL: gl_model.c has no definition `{signature}`")
    start = SRC.index(signature + "\n{")
    i, depth = SRC.index("{", start) + 1, 1
    while depth:
        if SRC.startswith("/*", i):
            i = SRC.index("*/", i) + 2
            continue
        if SRC.startswith("//", i):
            i = SRC.index("\n", i)
            continue
        ch = SRC[i]
        if ch in "\"'":
            i += 1
            while SRC[i] != ch:
                i += 2 if SRC[i] == "\\" else 1
        depth += (ch == "{") - (ch == "}")
        i += 1
    return SRC[start:i]


reload = function("void Mod_ReloadTextures (void)")

selection = reload[:reload.index("\t// Reload alias models and sprites")] + "}\n"
harness = r'''
#include <stdio.h>
#include <stdbool.h>
typedef bool qboolean;
#include <string.h>
#define NL_PRESENT 0
#define NL_NEEDS_LOADED 1
#define NL_UNREFERENCED 2
enum { mod_brush, mod_sprite, mod_alias };
typedef struct {
	char name[16];
	const char *pending_bsp;
	unsigned gl_texturenum, gl_fb_texturenum, gl_norm_texturenum, gl_gloss_texturenum;
	bool gl_orm;
} texture_t;
static struct { int integer; } r_texture_streaming, r_external_textures = {1},
	r_legacy_special_trans_alpha, gl_fullbrights;
static unsigned int mod_texture_settings;
static bool gl_materialmaps_present;
typedef struct { char name[64]; int type, needload, numtextures; texture_t **textures; } qmodel_t;
static qmodel_t mod_known[16];
static int mod_numknown;
static qmodel_t *mod_texture_world;
static unsigned int mod_mapdirs;
static unsigned int IMG_SetTextureMap (const char *world)
{ return !strcmp (world, "maps/demo1.bsp"); }
static char log_[1024];
static int batch_depth;
static void FS_LookupBatchBegin (void) { batch_depth++; }
static void FS_LookupBatchEnd (void) { batch_depth--; }
static void Mod_UploadBrushTexture (texture_t *tx, const char *modelname)
{
	strcat (log_, modelname); strcat (log_, ":"); strcat (log_, tx->name); strcat (log_, " ");
	tx->gl_texturenum = 1;
	if (!strcmp(tx->name, "crate"))
		tx->gl_gloss_texturenum = tx->gl_orm = 1;
}
''' + "\n".join(line for line in GLQUAKE.splitlines() if line.startswith("#define R_TEX_PENDING_"))
harness += "\n" + "\n".join(function(sig) for sig in (
    "static unsigned int Mod_TextureSettings (void)",
    "static unsigned int Mod_ActiveTextureSettings (void)",
    "unsigned int R_TextureSettingsPending (void)",
    "static void Mod_PrepareBrushTexture (texture_t *tx, const char *modelname)",
    "void Mod_UploadPendingTexture (texture_t *tx)",
    "static void Mod_ReloadBrushTextures (qmodel_t *mod)",
    "qboolean Mod_MaterialMapsPresent (void)",
)) + "\n" + selection + r'''
static texture_t w0 = {"rtex001"}, w1 = {"sky1"}, b0 = {"crate"};
static texture_t *world_tex[] = { &w0, NULL, &w1 }, *bsp_tex[] = { &b0 };
static void add (const char *n, int type, int nl, texture_t **t, int nt)
{ qmodel_t *m = &mod_known[mod_numknown++]; strcpy (m->name, n); m->type = type; m->needload = nl; m->textures = t; m->numtextures = nt; }
int main (void)
{
	/* cl.worldmodel is not even declared: the world is reached through
	 * mod_known whether or not the client has parsed serverdata yet. */
	add ("maps/demo1.bsp", mod_brush, NL_PRESENT, world_tex, 3);
	mod_texture_world = &mod_known[0];
	add ("*1", mod_brush, NL_PRESENT, world_tex, 3);
	add ("models/crate.bsp", mod_brush, NL_PRESENT, bsp_tex, 1);
	add ("maps/old.bsp", mod_brush, NL_UNREFERENCED, bsp_tex, 1);
	add ("maps/next.bsp", mod_brush, NL_NEEDS_LOADED, bsp_tex, 1);
	add ("models/paladin.mdl", mod_alias, NL_PRESENT, bsp_tex, 1);
	add ("", mod_brush, NL_PRESENT, bsp_tex, 1);
	Mod_ReloadTextures ();
	if (!mod_mapdirs || strcmp (log_, "maps/demo1.bsp:rtex001 maps/demo1.bsp:sky1 models/crate.bsp:crate ")) {
		printf ("got: %s\n", log_);
		return 1;
	}
	if (!gl_materialmaps_present)
		return 2;
	gl_fullbrights.integer = r_legacy_special_trans_alpha.integer = 1;
	if (R_TextureSettingsPending () != (R_TEX_PENDING_FULLBRIGHTS | R_TEX_PENDING_LEGACY_ALPHA))
		return 6;
	gl_fullbrights.integer = 0;
	if (R_TextureSettingsPending () != R_TEX_PENDING_LEGACY_ALPHA)
		return 7;
	log_[0] = 0;
	r_texture_streaming.integer = 1;
	Mod_ReloadTextures ();
	if (strcmp (log_, "maps/demo1.bsp:sky1 ") || w0.gl_texturenum || b0.gl_orm ||
	    gl_materialmaps_present || !w0.pending_bsp || !b0.pending_bsp || w1.pending_bsp)
		return 3;
	if (R_TextureSettingsPending ())
		return 8;
	r_external_textures.integer = 0;
	if (R_TextureSettingsPending () != R_TEX_PENDING_EXTERNAL)
		return 9;
	Mod_UploadPendingTexture (&b0);
	if (strcmp (log_, "maps/demo1.bsp:sky1 models/crate.bsp:crate ") ||
	    b0.pending_bsp || !b0.gl_texturenum || !b0.gl_orm || !Mod_MaterialMapsPresent () || batch_depth)
		return 4;
	Mod_ReloadTextures ();
	if (R_TextureSettingsPending () || w0.pending_bsp || !w0.gl_texturenum)
		return 10;
	r_external_textures.integer = 1;
	r_texture_streaming.integer = 0;
	Mod_ReloadTextures ();
	if (R_TextureSettingsPending () || w0.pending_bsp || !w0.gl_texturenum || !gl_materialmaps_present)
		return 5;
	mod_texture_world = NULL;
	gl_fullbrights.integer = 1;
	if (R_TextureSettingsPending ())
		return 11;
	return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c, exe = os.path.join(tmp, "t.c"), os.path.join(tmp, "t")
    Path(c).write_text(harness)
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Werror", "-o", exe, c], check=True)
    subprocess.run([exe], check=True)
print("PASS vid_restart re-uploads the loaded brush models (#430)")
