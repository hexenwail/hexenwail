#!/usr/bin/env python3
"""The planar water reflection's pass is wired where it has to be (#30).

engine/tests/waterreflect_test.c checks the maths (presets, target size,
mirrored eye, plane score, oblique near plane in both clip conventions).
This pins what a refactor drops without a compile error:

  * r_water_planar is "0" and archived, registered from R_Init; the
    target is freed on vid shutdown before the shaders; the Advanced
    Graphics menu has its row;
  * R_RenderView runs the pass after the view's R_RenderScene and before
    its first liquid; the pass reads the view's viewport BEFORE
    R_WaterReflect_Begin sets the target's (reading it after left the main
    view drawing its liquids and gun into a quarter of the screen at the
    half-resolution presets), counts no frame of its own, and puts back
    the visible and translucent entity lists, the matrices, the cull face
    and the liquid chains;
  * during the pass: the view's leaf and marks (R_SetupFrame, R_MarkLeaves),
    the target's viewport, the floor-mirror flip, the oblique projection
    after the light grid, and no shadow maps, SSAO, GPU world cull or Hi-Z
    history -- all of which belong to the view;
  * quality 1 draws no entities;
  * EmitWaterPolys leaves the reflecting plane out of its own reflection,
    draws it through the WATER_REFLECTION programs, and puts the uniform
    back after; R_SetWorldFrag, which rewrites every lane a world stage
    reads, writes the water lanes as last set;
  * both liquid shaders take the planar branch only for u_water_planar > 0,
    so every other draw (and Shinywater) is as it was, and blend so an
    opaque liquid stays opaque.

The refraction (#1304 W2), r_water_refract:
  * "0" and archived, its strength DarkPlaces' "0.01", both registered; an
    Advanced Graphics row;
  * a second pass after the reflection's, from the view's own eye and
    angles, with the view's entity list (the mirrored player off), every
    entity, its own chains, and no frame count; unflipped in R_SetupGL; the
    clip plane a unit ABOVE the water, facing down; its own column;
  * a target two columns wide only when RefractWanted says so (cvar, a
    translucent face, the eye's height, the texture limit); the refraction
    is shown only by the view's own liquids, not in either pass or the
    mirror's, and only on the chosen plane's world water faces;
  * R_DrawWaterSurfaces draws those faces with the opaque liquids (depth,
    no blend) at the liquid's alpha, bracketed for the uniform;
  * the shaders mix the fogged liquid over the refraction by its alpha,
    opaque out, and only on a refracting face, never in an OIT twin;
    the rippled lookup falls back where the refraction drew nothing.

Run with --mutants to prove each check fails when its line is broken.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = {
    "wr": "engine/h2shared/gl_waterreflect.c",
    "rmisc": "engine/hexen2/gl_rmisc.c",
    "vid": "engine/h2shared/gl_vidsdl.c",
    "menu": "engine/hexen2/menu.c",
    "rmain": "engine/hexen2/gl_rmain.c",
    "rsurf": "engine/hexen2/gl_rsurf.c",
    "marks": "engine/hexen2/r_markleaves.inc",
    "warp": "engine/h2shared/gl_warp.c",
    "inc": "engine/shaders/waterreflect.inc",
    "world": "engine/shaders/sworld_frag.glsl",
    "alias": "engine/shaders/salias_frag.glsl",
    "uniforms": "engine/h2shared/gl_uniforms.c",
}


def strip_c(s):
    s = re.sub(r"/\*.*?\*/", lambda m: " " * len(m.group(0)), s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


def body(code, head):
    m = re.search(head, code)
    if not m:
        return ""
    i = code.find("{", m.end())
    depth = 0
    for j in range(i, len(code)):
        if code[j] == "{":
            depth += 1
        elif code[j] == "}":
            depth -= 1
            if depth == 0:
                return code[i:j + 1]
    return ""


def squash(s):
    return re.sub(r"\s+", " ", s)


def check(src):
    errs = []
    c = {k: squash(strip_c(v)) for k, v in src.items()}

    def need(text, what, where):
        if squash(what) not in text:
            errs.append(f"{where}: missing `{what}`")

    def order(text, whats, where):
        at = 0
        for w in whats:
            i = text.find(squash(w), at)
            if i < 0:
                errs.append(f"{where}: `{w}` missing or out of order ({' / '.join(whats)})")
                return
            at = i + len(squash(w))

    need(c["wr"], 'cvar_t r_water_planar = {"r_water_planar", "0", CVAR_ARCHIVE};', "gl_waterreflect.c")
    need(body(c["wr"], r"void R_WaterReflect_Init \(void\)"), "Cvar_RegisterVariable (&r_water_planar);",
         "R_WaterReflect_Init")
    need(body(c["rmisc"], r"void R_Init \(void\)"), "R_WaterReflect_Init ();", "R_Init")
    order(c["vid"], ["R_WaterReflect_Shutdown ();", "GL_Shaders_Shutdown();"], "gl_vidsdl.c shutdown")
    need(c["menu"], '{"Planar Water", &r_water_planar,', "menu.c (Advanced Graphics row)")

    rm = c["rmain"]
    view = body(rm, r"void R_RenderView \(void\)")
    order(view, ["R_RenderScene ();", "R_WaterReflect ();", "R_DrawWaterSurfaces (WATER_PHASE_OPAQUE);"],
          "R_RenderView")
    p = body(rm, r"static void R_WaterReflect \(void\)")
    order(p, ["R_WaterReflect_BeginFrame ();", "R_GetViewport (viewport);", "R_WaterReflect_Stash ();",
              "R_WaterReflect_Begin ()", "r_framecount--;", "R_RenderScene ();",
              "R_DrawWaterSurfaces (WATER_PHASE_ALL);", "R_WaterReflect_End ();",
              "cl_numvisedicts = numvisedicts;", "cl_numtransvisedicts = ntrans;",
              "cl_numtranswateredicts = ntranswater;",
              "R_SetViewport (viewport[0], viewport[1], viewport[2], viewport[3]);",
              "GL_LoadMatrixf (proj);", "GL_LoadMatrixf (world);", "R_SetCullFace (GL_FRONT);",
              "R_SetFrustum ();", "R_LightCluster_Update ();", "R_WaterReflect_Unstash ();"], "R_WaterReflect")
    need(p, "if (mirror || !R_WaterReflect_Choose (r_origin, &height, &scale, &entities)) return;",
         "R_WaterReflect")
    need(p, "r_waterpass_entities = entities;", "R_WaterReflect")
    # The mirrored pass's own frame count, ahead of the refraction's.
    order(p, ["r_waterpass_entities = entities;", "r_framecount--;", "R_RenderScene ();",
              "if (R_WaterReflect_WantRefraction ())"], "R_WaterReflect (reflection)")
    need(body(rm, r"static void R_DrawEntitiesOnList \(void\)"),
         "if (r_waterpass && !r_waterpass_entities) return;", "R_DrawEntitiesOnList")

    frame = body(rm, r"static void R_SetupFrame \(void\)")
    need(frame, "if (!r_waterpass) { r_oldviewleaf = r_viewleaf;", "R_SetupFrame")
    setup = body(rm, r"static void R_SetupGL \(void\)")
    need(setup, "if (r_waterpass) R_WaterReflect_Viewport (glx + x, gly + y2, w, h); else R_SetViewport",
         "R_SetupGL")
    need(setup, "else if (r_waterpass && !R_WaterReflect_RefractPass ()) { GL_Scalef(1, -1, 1); "
                "R_SetCullFace (GL_BACK); }", "R_SetupGL")
    order(setup, ["R_LightCluster_BindForAlias ();", "if (r_waterpass) R_WaterReflect_Oblique ();",
                  "if (!mirror && !r_waterpass) {", "R_Shadow_Prepare ();"], "R_SetupGL")
    scene = body(rm, r"static void R_RenderScene \(void\)")
    need(scene, "if (!r_waterpass) R_SSAO_CaptureWorld ();", "R_RenderScene")
    need(scene, "if (!r_waterpass) R_SSAO_Apply ();", "R_RenderScene")
    need(c["marks"], "if (mirror || r_waterpass) return;", "R_MarkLeaves")
    need(c["rsurf"], "r_drawworld.integer && !mirror && !r_waterpass &&", "R_DrawWorld (GPU cull)")
    need(c["rsurf"], "else if (!mirror && !r_waterpass) R_HiZ_ForgetView ();", "R_DrawWorld (Hi-Z)")

    wr = c["wr"]
    need(body(wr, r"void R_WaterReflect_Oblique \(void\)"),
         "WaterReflect_EyePlane (r_world_matrix, wr_height - WATERREFLECT_CLIP_BIAS, c)",
         "R_WaterReflect_Oblique")
    need(body(wr, r"void R_WaterReflect_Oblique \(void\)"),
         "WaterReflect_Oblique (proj, c, gl_clipcontrol_able)", "R_WaterReflect_Oblique")
    need(body(wr, r"qboolean R_WaterReflect_Surface \("),
         "if (!wr_ready || r_waterpass || !wr_plane || fa->plane != wr_plane", "R_WaterReflect_Surface")
    need(body(wr, r"qboolean R_WaterReflect_Hidden \("), "return r_waterpass && fa->plane == wr_plane;",
         "R_WaterReflect_Hidden")
    need(body(wr, r"void R_WaterReflect_Release \(void\)"), "R_SetWaterReflectU (0.0f, 0.0f, 0.0f, 0.0f);",
         "R_WaterReflect_Release")
    choose = body(wr, r"qboolean R_WaterReflect_Choose \(")
    need(choose, "!WR_Water (t)", "R_WaterReflect_Choose (water only)")
    need(choose, "!WR_WorldFace (s)", "R_WaterReflect_Choose (world faces only)")
    need(choose, "fabsf (s->plane->normal[2]) < WATERREFLECT_MIN_NZ", "R_WaterReflect_Choose (level only)")

    emit = body(c["warp"], r"void EmitWaterPolys \(msurface_t \*fa\)")
    order(emit, ["if (R_WaterReflect_Hidden (fa)) return;", "R_WaterReflect_Surface (fa)",
                 "GL_ImmEnd (GL_TRIANGLES, prog);", "if (planar) R_WaterReflect_Release ();"], "EmitWaterPolys")

    # A lit liquid draws through R_SetWorldFrag, which rewrites every
    # FragParams lane a world stage reads: the water lanes as last set.
    need(body(c["uniforms"], r"void R_SetWorldFrag \("),
         "R_SetWaterReflectU (water_planar[0], water_planar[1], water_planar[2], water_planar[3]);",
         "R_SetWorldFrag")
    need(body(c["uniforms"], r"void R_SetWaterReflectU \("), "water_planar[0] = scale;", "R_SetWaterReflectU")

    inc = c["inc"]
    need(inc, "return vec4((f * refl + (1.0 - f) * color.a * color.rgb) / max(a, 1e-4), a);", "waterreflect.inc")
    need(inc, "float a = color.a + f * (1.0 - color.a);", "waterreflect.inc")
    for k in ("world", "alias"):
        s = c[k]
        need(s, '#ifdef WATER_REFLECTION #include "waterreflect.inc" #endif', f"{FILES[k]}")
        need(s, "if (u_water_planar > 0.0) color = WaterReflectBlend(color, reflection, "
                "WaterFresnel(u_water_eyeheight, v_fogdist)); else color.rgb *= 1.0 + reflection;",
             f"{FILES[k]}")
        need(s, "u_water_planar > 0.0 ? WaterReflectSample(u_watertex, v_texcoord)", f"{FILES[k]}")

    # ---- the refraction (#1304 W2) ----
    need(wr, 'cvar_t r_water_refract = {"r_water_refract", "0", CVAR_ARCHIVE};', "gl_waterreflect.c")
    need(wr, 'cvar_t r_water_refractdistort = {"r_water_refractdistort", "0.01", CVAR_ARCHIVE};',
         "gl_waterreflect.c")
    init = body(wr, r"void R_WaterReflect_Init \(void\)")
    need(init, "Cvar_RegisterVariable (&r_water_refract);", "R_WaterReflect_Init")
    need(init, "Cvar_RegisterVariable (&r_water_refractdistort);", "R_WaterReflect_Init")
    need(c["menu"], '{"Refraction", &r_water_refract,', "menu.c (Advanced Graphics row)")

    order(p, ["R_DrawWaterSurfaces (WATER_PHASE_ALL);", "R_DrawTransEntitiesOnList (false);",
              "if (R_WaterReflect_WantRefraction ()) {", "VectorCopy (vieworg, r_refdef.vieworg);",
              "VectorCopy (viewangles, r_refdef.viewangles);", "cl_numvisedicts = numvisedicts;",
              "r_waterpass_entities = true;", "R_WaterReflect_BeginRefraction ();", "r_framecount--;",
              "R_RenderScene ();", "R_DrawTransEntitiesOnList (true);",
              "R_DrawWaterSurfaces (WATER_PHASE_ALL);", "R_DrawTransEntitiesOnList (false); }",
              "R_WaterReflect_End ();"], "R_WaterReflect (refraction)")

    obl = body(wr, r"void R_WaterReflect_Oblique \(void\)")
    need(obl, "if (wr_refract_pass) ok = WaterReflect_EyePlaneBelow (r_world_matrix, "
              "wr_height + WATERREFLECT_CLIP_BIAS, c);", "R_WaterReflect_Oblique (refraction)")
    need(body(wr, r"void R_WaterReflect_Viewport \("),
         "WaterReflect_AtlasRect (rect, wr_scale, wr_colw, wr_h, wr_refract_pass ? 1 : 0, out);",
         "R_WaterReflect_Viewport")
    begin = body(wr, r"qboolean R_WaterReflect_Begin \(void\)")
    need(begin, "wr_cols = WaterReflect_RefractWanted (r_water_refract.value, wr_translucent, wr_eyeheight, "
                "tw, gl_hardware_max_size) ? 2 : 1;", "R_WaterReflect_Begin")
    need(begin, "if (!WR_EnsureTarget (tw * wr_cols, th, fmt))", "R_WaterReflect_Begin")
    need(choose, "if (!cand[k].translucent && R_LiquidDrawAlpha (t) < 1.0f)", "R_WaterReflect_Choose (translucent)")
    need(choose, "wr_translucent = cand[best].translucent;", "R_WaterReflect_Choose (translucent)")
    need(body(wr, r"void R_WaterReflect_BeginRefraction \(void\)"),
         "m->textures[i]->texturechain = NULL;", "R_WaterReflect_BeginRefraction")
    need(body(wr, r"qboolean R_WaterReflect_WantRefraction \(void\)"),
         "return r_waterpass && !wr_refract_pass && wr_cols == 2;", "R_WaterReflect_WantRefraction")
    need(body(wr, r"void R_WaterReflect_End \(void\)"),
         "wr_refract_ready = wr_refract_pass; wr_refract_pass = false;", "R_WaterReflect_End")
    need(body(wr, r"void R_WaterReflect_BeginFrame \(void\)"),
         "wr_refract_pass = wr_refract_ready = wr_refract_draw = false; wr_cols = 1;", "R_WaterReflect_BeginFrame")
    need(body(wr, r"qboolean R_WaterReflect_RefractReady \(void\)"),
         "return wr_refract_ready && !r_waterpass && !mirror;", "R_WaterReflect_RefractReady")
    need(body(wr, r"qboolean R_WaterReflect_Refracts \("),
         "return R_WaterReflect_RefractReady () && fa->plane == wr_plane && WR_WorldFace (fa) && "
         "WR_Water (fa->texinfo->texture);", "R_WaterReflect_Refracts")
    surf = body(wr, r"qboolean R_WaterReflect_Surface \(")
    need(surf, "R_SetWaterRefractU ((wr_refract_draw && wr_refract_ready) ? 1.0f : 0.0f, "
               "distort * R_WaterWarpAmount (), wr_cols == 2 ? 2.0f : 0.0f);", "R_WaterReflect_Surface")
    need(body(wr, r"void R_WaterReflect_Release \(void\)"), "R_SetWaterRefractU (0.0f, 0.0f, 0.0f);",
         "R_WaterReflect_Release")

    rs = c["rsurf"]
    dws = body(rs, r"void R_DrawWaterSurfaces \(int phase\)")
    order(dws, ["is_opaque = (a >= 1.0f);",
                "if (!is_opaque && phase != WATER_PHASE_TRANSLUCENT && R_WaterReflect_RefractReady ()) "
                "{ R_DrawRefractingLiquids (t, a);",
                "if (phase == WATER_PHASE_OPAQUE && !is_opaque) continue;"], "R_DrawWaterSurfaces")
    drl = body(rs, r"static void R_DrawRefractingLiquids \(")
    order(drl, ["if (!R_WaterReflect_Refracts (s)) {", "R_OpaqueWaterState ();", "GL_ImmColor4f (1, 1, 1, a);",
                "R_WaterReflect_RefractDraw (true);", "EmitWaterPolys (s);", "*link = s->texturechain;",
                "R_WaterReflect_RefractDraw (false);"], "R_DrawRefractingLiquids")
    need(body(rs, r"float R_LiquidDrawAlpha \("), "return a >= 1.0f ? R_ForcedLiquidAlpha (t) : a;",
         "R_LiquidDrawAlpha")

    need(body(c["uniforms"], r"void R_SetWorldFrag \("),
         "R_SetWaterRefractU (water_refract[0], water_refract[1], water_refract[2]);", "R_SetWorldFrag")
    need(body(c["uniforms"], r"void R_SetWaterRefractU \("), "water_refract[0] = on;", "R_SetWaterRefractU")

    need(inc, "return vec4(color.rgb * color.a + (1.0 - color.a) * refr, 1.0);", "waterreflect.inc")
    need(inc, "if (r.a < 0.5) r = textureLod(tex, WaterColumnUV(cuv, colw, 1.0), 0.0);", "waterreflect.inc")
    need(inc, "WaterColumnUV(cuv - wobble * u_water_refract_offset, colw, 1.0)", "waterreflect.inc")
    need(inc, "WaterColumnUV(cuv + wobble * u_water_offset, colw, 0.0)", "waterreflect.inc")
    need(inc, "if (u_water_columns > 1.5) {", "waterreflect.inc")
    need(inc, "#ifndef OIT vec3 WaterRefractSample(", "waterreflect.inc")
    for k in ("world", "alias"):
        order(c[k], ["color.rgb = mix(u_fog_color, color.rgb, fog);",
                     "#if defined(WATER_REFLECTION) && !defined(OIT)",
                     "if (u_water_refract > 0.0) color = WaterRefractBlend(color, "
                     "WaterRefractSample(u_watertex, v_texcoord)); #endif"], f"{FILES[k]} (refraction)")
    return errs


MUTANTS = [
    ("wr", '{"r_water_planar", "0", CVAR_ARCHIVE}', '{"r_water_planar", "1", CVAR_ARCHIVE}'),
    ("wr", '{"r_water_planar", "0", CVAR_ARCHIVE}', '{"r_water_planar", "0", CVAR_NONE}'),
    ("rmisc", "R_WaterReflect_Init ();", ";"),
    ("vid", "R_WaterReflect_Shutdown ();", ";"),
    ("menu", "&r_water_planar,", "&r_water_reflection,"),
    ("rmain", "\tR_WaterReflect ();", "\t;"),
    ("rmain", "\tR_GetViewport (viewport);\n\tR_WaterReflect_Stash ();", "\tR_WaterReflect_Stash ();"),
    ("rmain", "\tr_framecount--;\n", "\n"),
    ("rmain", "\tcl_numvisedicts = numvisedicts;\n", "\n"),
    ("rmain", "\tR_WaterReflect_Unstash ();\n}", "}"),
    ("rmain", "if (r_waterpass && !r_waterpass_entities)", "if (0)"),
    ("rmain", "if (!r_waterpass)\n\t{\n\t\tr_oldviewleaf", "if (1)\n\t{\n\t\tr_oldviewleaf"),
    ("rmain", "R_WaterReflect_Viewport (glx + x, gly + y2, w, h);", "R_SetViewport (glx + x, gly + y2, w, h);"),
    ("rmain", "\tif (r_waterpass)\n\t\tR_WaterReflect_Oblique ();", "\t;"),
    ("rmain", "if (!mirror && !r_waterpass)\n\t{", "if (!mirror)\n\t{"),
    ("rmain", "\t\tR_SSAO_CaptureWorld ();", "\t\t;"),
    ("marks", "if (mirror || r_waterpass)", "if (mirror)"),
    ("rsurf", "!mirror && !r_waterpass &&", "!mirror &&"),
    ("rsurf", "else if (!mirror && !r_waterpass)", "else if (!mirror)"),
    ("wr", "wr_height - WATERREFLECT_CLIP_BIAS", "wr_height + WATERREFLECT_CLIP_BIAS"),
    ("wr", "!wr_ready || r_waterpass ||", "!wr_ready ||"),
    ("wr", "return r_waterpass && fa->plane == wr_plane;", "return false;"),
    ("wr", "!WR_WorldFace (s)", "0"),
    ("wr", "|| !WR_Water (t))", ")"),
    ("warp", "\tif (planar)\n\t\tR_WaterReflect_Release ();", "\t;"),
    ("inc", "float a = color.a + f * (1.0 - color.a);", "float a = color.a * f;"),
    ("world", "if (u_water_planar > 0.0)\n", "if (u_water_planar >= 0.0)\n"),
    ("alias", "if (u_water_planar > 0.0)\n", "if (true)\n"),
    ("uniforms", "\tR_SetWaterReflectU (water_planar[0], water_planar[1], water_planar[2], water_planar[3]);\n", "\n"),
    ("uniforms", "water_planar[0] = scale;", ";"),
    # the refraction (#1304 W2)
    ("wr", '{"r_water_refract", "0", CVAR_ARCHIVE}', '{"r_water_refract", "1", CVAR_ARCHIVE}'),
    ("wr", '{"r_water_refract", "0", CVAR_ARCHIVE}', '{"r_water_refract", "0", CVAR_NONE}'),
    ("wr", "Cvar_RegisterVariable (&r_water_refractdistort);", ";"),
    ("menu", "&r_water_refract,", "&r_water_planar,"),
    ("rmain", "r_waterpass && !R_WaterReflect_RefractPass ()", "r_waterpass"),
    ("rmain", "\t\tcl_numvisedicts = numvisedicts;\n\t\tr_waterpass_entities = true;",
              "\t\tr_waterpass_entities = true;"),
    ("rmain", "r_waterpass_entities = true;", "r_waterpass_entities = entities;"),
    ("rmain", "\t\tR_WaterReflect_BeginRefraction ();\n\t\tr_framecount--;", "\t\tR_WaterReflect_BeginRefraction ();"),
    ("rmain", "\t\tVectorCopy (vieworg, r_refdef.vieworg);\n", "\n"),
    ("wr", "wr_height + WATERREFLECT_CLIP_BIAS, c);", "wr_height - WATERREFLECT_CLIP_BIAS, c);"),
    ("wr", "ok = WaterReflect_EyePlaneBelow (", "ok = WaterReflect_EyePlane ("),
    ("wr", "wr_refract_pass ? 1 : 0, out);", "0, out);"),
    ("wr", "if (!WR_EnsureTarget (tw * wr_cols, th, fmt))", "if (!WR_EnsureTarget (tw, th, fmt))"),
    ("wr", "wr_translucent, wr_eyeheight,", "true, wr_eyeheight,"),
    ("wr", "R_LiquidDrawAlpha (t) < 1.0f", "R_LiquidDrawAlpha (t) <= 1.0f"),
    ("wr", "\t\t\tm->textures[i]->texturechain = NULL;\n", "\n"),
    ("wr", "return wr_refract_ready && !r_waterpass && !mirror;", "return wr_refract_ready && !r_waterpass;"),
    ("wr", "return wr_refract_ready && !r_waterpass && !mirror;", "return wr_refract_ready && !mirror;"),
    ("wr", "R_WaterReflect_RefractReady () && fa->plane == wr_plane &&", "R_WaterReflect_RefractReady () &&"),
    ("wr", "\twr_refract_ready = wr_refract_pass;\n", "\n"),
    ("wr", "(wr_refract_draw && wr_refract_ready) ? 1.0f", "wr_refract_ready ? 1.0f"),
    ("wr", "wr_cols == 2 ? 2.0f : 0.0f", "0.0f"),
    ("wr", "\tR_SetWaterRefractU (0.0f, 0.0f, 0.0f);\n", "\n"),
    ("rsurf", "phase != WATER_PHASE_TRANSLUCENT && R_WaterReflect_RefractReady ()", "R_WaterReflect_RefractReady ()"),
    ("rsurf", "\t\t\tR_WaterReflect_RefractDraw (true);\n", "\n"),
    ("rsurf", "\t\t\tGL_ImmColor4f (1, 1, 1, a);\n", "\n"),
    ("rsurf", "return a >= 1.0f ? R_ForcedLiquidAlpha (t) : a;", "return a;"),
    ("uniforms", "\tR_SetWaterRefractU (water_refract[0], water_refract[1], water_refract[2]);\n", "\n"),
    ("inc", "(1.0 - color.a) * refr, 1.0);", "(1.0 - color.a) * refr, color.a);"),
    ("inc", "    if (r.a < 0.5)\n", "    if (false)\n"),
    ("inc", "cuv - wobble * u_water_refract_offset, colw, 1.0", "cuv - wobble * u_water_refract_offset, colw, 0.0"),
    ("world", "if (u_water_refract > 0.0)\n", "if (true)\n"),
    ("alias", "#if defined(WATER_REFLECTION) && !defined(OIT)\n    /* The refraction",
              "#if defined(WATER_REFLECTION)\n    /* The refraction"),
]


def main():
    src = {k: (ROOT / v).read_text() for k, v in FILES.items()}
    errs = check(src)
    for e in errs:
        print("FAIL:", e)
    if errs:
        sys.exit(1)
    if "--mutants" in sys.argv:
        survived = 0
        for k, old, new in MUTANTS:
            if old not in src[k]:
                print(f"FAIL: mutant source `{old!r}` not in {FILES[k]}")
                survived += 1
                continue
            m = dict(src)
            m[k] = src[k].replace(old, new, 1)
            if not check(m):
                print(f"FAIL: mutant survived: {FILES[k]}: `{old!r}` -> `{new!r}`")
                survived += 1
        if survived:
            sys.exit(1)
        print(f"PASS planar water reflection and refraction wiring, {len(MUTANTS)} mutants caught "
              "(#30, #1304 W2)")
    else:
        print("PASS planar water reflection and refraction wiring (#30, #1304 W2)")


if __name__ == "__main__":
    main()
