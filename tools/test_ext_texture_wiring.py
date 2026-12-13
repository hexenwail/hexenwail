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
  both layers, and has IMG_AverageOpaqueColor write skyflatcolor in place
  (no per-index copy to get wrong; imgcheck covers the average itself).
* Font/conback overrides (gl_draw.c) are never allocated between two static
  textures, because the purge works by slot below gl_texlevel:
  - Draw_Init does NOT apply them; it is in the middle of the static set;
  - Draw_ReInit applies them after its last static, VID_ChangeVideoMode
    after the map's textures, and D_FlushCaches straight after each purge;
  - Draw_ApplyExternalFonts assigns all four handles and never returns
    early; Draw_ExternalFont falls back to the LMP texture only when the
    cvar is off or no file resolved.
* gl_rmisc.c registers r_texture_external_hud BEFORE setting its callback:
  Cvar_RegisterVariable clears var->callback.

Each check was confirmed to fail against a copy of the source with that
piece of wiring removed or altered (including an early return in
Draw_ApplyExternalFonts and an extra condition on the fallback guard).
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
    require(r"IMG_AverageOpaqueColor\s*\(\s*&alpha\s*,\s*skyflatcolor\s*\)\s*;",
            sky, "IMG_AverageOpaqueColor writes skyflatcolor in place, from the front layer")
    if re.search(r"skyflatcolor\s*\[", sky):
        errors.append("R_InitSkyReplacement copies skyflatcolor per index; let IMG_AverageOpaqueColor write it")

    rmisc = source("engine/hexen2/gl_rmisc.c")
    flush = function(rmisc, "void D_FlushCaches (")
    require(r"D_ClearOpenGLTextures\s*\(\s*gl_texlevel\s*\)\s*;\s*Draw_ApplyExternalFonts\s*\(\s*\)",
            flush, "D_FlushCaches re-applies the font overrides right after the purge")
    require(r"Cvar_RegisterVariable\s*\(\s*&r_texture_external_hud\s*\)\s*;\s*"
            r"Cvar_SetCallback\s*\(\s*&r_texture_external_hud\s*,\s*Draw_ExternalHud_f\s*\)",
            rmisc, "the r_texture_external_hud callback is set after registration")

    draw = source("engine/h2shared/gl_draw.c")
    init = function(draw, "void Draw_Init (void)")
    require(r"conback_lmp\s*=\s*conback\s*;", init, "Draw_Init records the LMP textures")
    if "Draw_ApplyExternalFonts" in init:
        errors.append("Draw_Init applies the overrides: they would land inside the static set")

    apply_ = function(draw, "void Draw_ApplyExternalFonts (void)")
    body = apply_[apply_.index("{") + 1:-1]
    want = [
        r'char_texture\s*=\s*Draw_ExternalFont\s*\(\s*""\s*,\s*char_texture_lmp\s*,',
        r'char_smalltexture\s*=\s*Draw_ExternalFont\s*\(\s*""\s*,\s*char_smalltexture_lmp\s*,',
        r'char_menufonttexture\s*=\s*Draw_ExternalFont\s*\(\s*""\s*,\s*char_menufonttexture_lmp\s*,',
        r'conback\s*=\s*Draw_ExternalFont\s*\(\s*""\s*,\s*conback_lmp\s*,',
    ]
    for w in want:
        require(w, body, "Draw_ApplyExternalFonts assigns " + w.split("\\s")[0])
    statements = [x.strip() for x in body.split(";") if x.strip()]
    if len(statements) != 4 or re.search(r"\breturn\b|\bif\b|\bgoto\b", body):
        errors.append("Draw_ApplyExternalFonts must be exactly the four assignments, no early exit "
                      "(found %d statements)" % len(statements))

    font = function(draw, "static GLuint Draw_ExternalFont (")
    guards = re.findall(r"if\s*\(([^)]*\)?)\)\s*return\s+embedded\s*;", font)
    if [g.replace(" ", "") for g in guards] != ["!r_texture_external_hud.integer", "!data"]:
        errors.append("Draw_ExternalFont falls back to the LMP texture only when the cvar is off "
                      "or nothing resolved (guards: %s)" % guards)

    reinit = function(draw, "void Draw_ReInit (void)")
    require(r"R_InitExtraTextures\s*\(\s*\)\s*;.*Draw_ApplyExternalFonts\s*\(\s*\)\s*;\s*draw_reinit\s*=\s*false",
            reinit, "Draw_ReInit applies the overrides after its last static")

    vid = source("engine/h2shared/gl_vidsdl.c")
    change = function(vid, "static void VID_ChangeVideoMode (int newmode)")
    require(r"Draw_Init\s*\(\s*\).*Mod_ReloadTextures\s*\(\s*\).*Draw_ApplyExternalFonts\s*\(\s*\)\s*;\s*draw_reinit\s*=\s*false",
            change, "VID_ChangeVideoMode applies the overrides after every static and the map's textures")

    if errors:
        sys.exit("FAIL:\n  " + "\n  ".join(errors))
    print("PASS sprite, sky and font-override wiring for jsHexen2 packs (#785)")


if __name__ == "__main__":
    main()
