#!/usr/bin/env python3
"""Pin the GL-side wiring of the jsHexen2 texture-pack layouts (#785).

engine/tests/img_load/imgcheck.c covers what img_load.c resolves.  These
call sites live in GL translation units that cannot be linked into a test,
so their shape is pinned against the source instead:

* Mod_LoadSpriteFrame asks for a replacement under the frame number it was
  given (group members arrive as frame*100+i), uploads it with
  GL_LoadReplacement, and withholds TEX_HOLEY only for a soft-alpha frame.
  The embedded frame keeps TEX_HOLEY.
* Mod_UploadBrushTexture runs R_InitSkyReplacement after R_InitSky, so the
  embedded sky is built first and a replacement can only displace it.
* R_InitSkyReplacement uploads nothing unless IMG_LoadSkyReplacement found
  both layers, and takes the r_fastsky colour from IMG_AverageOpaqueColor.
* D_FlushCaches re-applies the font/conback overrides straight after the
  map-texture purge.  They are loaded above gl_texlevel, so without this the
  fonts keep GL names the next map's textures are handed (the #785 review).
* gl_rmisc.c registers r_texture_external_hud BEFORE setting its callback:
  Cvar_RegisterVariable clears var->callback.

Each check was confirmed to fail against a copy of the source with that
piece of wiring removed.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]


def function(text, signature):
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def strip_comments(src):
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    src = re.sub(r"'(?:\\.|[^'\\\n])'", "' '", src)
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', src)


errors = []


def require(pattern, source, description):
    if not re.search(pattern, source, re.S):
        errors.append(description)


def source(rel):
    return strip_comments((ROOT / rel).read_text())


def main():
    model = source("engine/h2shared/gl_model.c")
    frame = function(model, "static void *Mod_LoadSpriteFrame (")
    require(r"IMG_LoadSpriteFrameReplacement\s*\(\s*loadmodel->name\s*,\s*framenum\s*,\s*&rep\s*\)",
            frame, "Mod_LoadSpriteFrame looks up loadmodel->name at the frame number it was given")
    require(r"if\s*\(\s*!\s*IMG_ReplacementHasSoftAlpha\s*\(\s*&rep\s*\)\s*\)\s*flags\s*\|=\s*TEX_HOLEY",
            frame, "a replaced frame keeps TEX_HOLEY unless it carries soft alpha")
    require(r"GL_LoadReplacement\s*\(\s*name\s*,\s*&rep\s*,\s*flags\s*\).*IMG_FreeReplacement\s*\(\s*&rep\s*\)",
            frame, "a replaced frame is uploaded with GL_LoadReplacement and then freed")
    require(r"else\s+pspriteframe->gl_texturenum\s*=\s*GL_LoadTexture\s*\([^;]*flags\s*\|\s*TEX_HOLEY\s*\)",
            frame, "the embedded frame still uploads with TEX_HOLEY")
    group = function(model, "static void *Mod_LoadSpriteGroup (")
    require(r"Mod_LoadSpriteFrame\s*\([^;]*framenum\s*\*\s*100\s*\+\s*i\s*\)",
            group, "group members are numbered framenum*100+i")

    upload = function(model, "static void Mod_UploadBrushTexture (")
    require(r"R_InitSky\s*\(\s*tx\s*\)\s*;\s*R_InitSkyReplacement\s*\(\s*tx->name\s*,\s*modelname\s*\)",
            upload, "R_InitSkyReplacement runs right after R_InitSky, per map")

    warp = source("engine/h2shared/gl_warp.c")
    sky = function(warp, "void R_InitSkyReplacement (")
    require(r"if\s*\(\s*!\s*IMG_LoadSkyReplacement\s*\([^;]*\)\s*\)\s*return\s*;",
            sky, "R_InitSkyReplacement returns before touching either layer when the pair is incomplete")
    require(r"return\s*;.*solidskytexture\s*=.*alphaskytexture\s*=",
            sky, "both layers are replaced only after the pair resolved")
    require(r"IMG_AverageOpaqueColor\s*\(\s*&alpha\s*,\s*flat\s*\).*skyflatcolor\[0\]\s*=\s*flat\[0\]",
            sky, "skyflatcolor comes from the replaced front layer")

    rmisc = source("engine/hexen2/gl_rmisc.c")
    flush = function(rmisc, "void D_FlushCaches (")
    require(r"D_ClearOpenGLTextures\s*\(\s*gl_texlevel\s*\)\s*;\s*Draw_ApplyExternalFonts\s*\(\s*\)",
            flush, "D_FlushCaches re-applies the font overrides right after the purge")
    require(r"Cvar_RegisterVariable\s*\(\s*&r_texture_external_hud\s*\)\s*;\s*"
            r"Cvar_SetCallback\s*\(\s*&r_texture_external_hud\s*,\s*Draw_ExternalHud_f\s*\)",
            rmisc, "the r_texture_external_hud callback is set after registration")

    draw = source("engine/h2shared/gl_draw.c")
    init = function(draw, "void Draw_Init (void)")
    require(r"conback_lmp\s*=\s*conback\s*;\s*Draw_ApplyExternalFonts\s*\(\s*\)",
            init, "Draw_Init records the LMP textures and then applies the overrides")

    if errors:
        sys.exit("FAIL:\n  " + "\n  ".join(errors))
    print("PASS sprite, sky and font-override wiring for jsHexen2 packs (#785)")


if __name__ == "__main__":
    main()
