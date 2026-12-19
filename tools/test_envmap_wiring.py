#!/usr/bin/env python3
"""The cubemap chrome's switches reach the draw, and nothing else (#31).

engine/tests/envmap_test.c checks the maths (strength, normal packing, the
cube's basis); tools/test_modelpimp_spawnflags.py the spawnflag.  This pins
the wiring between them, the part a refactor drops without a compile error:

  * r_skychrome is "0" and archived, registered by R_EnvMap_Init, which
    R_Init calls; the Advanced Graphics menu has its row;
  * every program-link path that sets up the TextEff samplers also gives
    u_envmap its unit (else GL reads the cube from unit 0, where a 2D
    sampler already sits: an invalid draw);
  * R_DrawAliasModel arms the effect only under `r_skychrome.value > 0.0f`,
    from the pimp grant and the skin's own _reflect/_gloss/_orm slots, and
    clears it otherwise, and again before the fullbright pass and on exit;
  * the instanced batch refuses a model that wants it (an instance record
    has no normal to stream), and the TEXEFF programs are picked for it;
  * the immediate MDL and MD3 loops stream the packed normal in lmcoord;
  * R_SetAliasCausticsU binds it after the TextEff chrome it displaces;
  * the skin loaders fill gl_reflect_texturenum and envmap_skin.

Run with --mutants to prove each check fails when its line is broken.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = {
    "envmap": "engine/h2shared/gl_envmap.c",
    "rmisc": "engine/hexen2/gl_rmisc.c",
    "menu": "engine/hexen2/menu.c",
    "shader": "engine/h2shared/gl_shader.c",
    "rmain": "engine/hexen2/gl_rmain.c",
    "uniforms": "engine/h2shared/gl_uniforms.c",
    "model": "engine/h2shared/gl_model.c",
    "skin": "engine/h2shared/gl_alias_skin.c",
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

    need(c["envmap"], 'cvar_t r_skychrome = {"r_skychrome", "0", CVAR_ARCHIVE};', "gl_envmap.c")
    need(body(c["envmap"], r"void R_EnvMap_Init \(void\)"), "Cvar_RegisterVariable (&r_skychrome);",
         "R_EnvMap_Init")
    need(body(c["rmisc"], r"void R_Init \(void\)"), "R_EnvMap_Init ();", "R_Init")
    need(c["menu"], '&r_skychrome,', "menu.c (Advanced Graphics row)")
    need(body(c["envmap"], r"void R_EnvMap_InitProgram \(GLuint program\)"),
         'R_ProgramSamplerUnit (program, loc, "u_envmap", ENVMAP_TMU);', "R_EnvMap_InitProgram")

    # every link path that sets up TextEff's samplers sets up u_envmap
    sh = c["shader"]
    texeff = [m.start() for m in re.finditer(r"R_TextEff_InitProgram \((\w|->)+\);", sh)]
    env = [m.start() for m in re.finditer(r"R_EnvMap_InitProgram \((\w|->)+\);", sh)]
    if len(texeff) < 3 or len(env) != len(texeff):
        errs.append(f"gl_shader.c: {len(texeff)} R_TextEff_InitProgram sites but "
                    f"{len(env)} R_EnvMap_InitProgram")
    need(sh, "R_EnvMap_CreateFallback ();", "gl_shader.c (fallback cube)")
    need(sh, "R_EnvMap_DeleteFallback ();", "gl_shader.c (fallback cube freed)")

    rm = c["rmain"]
    draw = body(rm, r"static void R_DrawAliasModel \(entity_t \*e\)")
    arm = re.search(r"if \(r_skychrome\.value > 0\.0f\) \{(.*?)\} else R_EnvMap_ClearAlias \(\);", draw)
    if not arm:
        errs.append("R_DrawAliasModel: the arming must be `if (r_skychrome.value > 0.0f) {...} "
                    "else R_EnvMap_ClearAlias ();`")
    else:
        a = arm.group(1)
        need(a, "qboolean pimp_env = (R_GetPimpFlags (e, NULL) & XF_ENVMAP) != 0;", "R_DrawAliasModel")
        need(a, "R_EnvMap_SetAlias (pimp_env, paliashdr->gl_reflect_texturenum[skinnum][anim_env], "
                "paliashdr->gl_gloss_texturenum[skinnum][anim_env], "
                "paliashdr->gl_orm[skinnum][anim_env]);", "R_DrawAliasModel")
        need(a, "R_EnvMap_SetAlias (pimp_env, 0, 0, false);", "R_DrawAliasModel (no skin)")
    if draw.count("R_EnvMap_ClearAlias ();") < 3:
        errs.append("R_DrawAliasModel: R_EnvMap_ClearAlias must also run before the fullbright "
                    "pass and on the way out")
    need(rm, "if (r_skychrome.value > 0.0f && R_EnvMap_Wanted (clmodel, R_GetPimpFlags (e, NULL))) "
             "return false;", "instanced eligibility")
    for fn in ("R_AliasProgram", "R_SkeletalProgram"):
        need(body(rm, rf"static const glprogram_t \*{fn} \("),
             "(r_texeff_live && R_TextEff_AliasChromeOn ()) || R_EnvMap_AliasOn ()", fn)
    for fn in (r"static void GL_DrawAliasFrame \(", r"static void GL_DrawAliasFrameMD3 \("):
        b = body(rm, fn)
        need(b, "do_env = !do_chrome && GL_AliasEnvSetup (", fn)
        need(b, "GL_AliasEnvNormal (&env,", fn)
        need(b, "if (do_chrome || do_env) GL_ImmLMCoord2f(tmp_chrome[idx][0], tmp_chrome[idx][1]);", fn)

    caus = body(c["uniforms"], r"void R_SetAliasCausticsU \(")
    i_t, i_e = caus.find("R_TextEff_BindAlias"), caus.find("R_EnvMap_BindAlias ();")
    if i_e < 0 or (i_t >= 0 and i_e < i_t):
        errs.append("R_SetAliasCausticsU: R_EnvMap_BindAlias () must follow the TextEff bind")

    need(c["skin"], "reflect = Mod_LoadReflectMap (path);", "Mod_LoadMeshSkin")
    need(body(c["skin"], r"GLuint Mod_LoadReflectMap \("),
         "if (!r_materialmaps.integer || !EnvMap_MaskName (matname, sizeof(matname), name)) return 0;",
         "Mod_LoadReflectMap")
    if "mod->envmap_skin = true;" not in c["model"] and "envmap_skin = true;" not in c["model"]:
        errs.append("gl_model.c: a loaded _reflect mask must set envmap_skin")
    return errs


MUTANTS = [
    ("envmap", '{"r_skychrome", "0", CVAR_ARCHIVE}', '{"r_skychrome", "1", CVAR_ARCHIVE}'),
    ("envmap", '{"r_skychrome", "0", CVAR_ARCHIVE}', '{"r_skychrome", "0", CVAR_NONE}'),
    ("envmap", "Cvar_RegisterVariable (&r_skychrome);", ";"),
    ("rmisc", "R_EnvMap_Init ();", ";"),
    ("menu", "&r_skychrome,", "&r_chrome,"),
    ("envmap", '"u_envmap", ENVMAP_TMU)', '"u_envmap", 0)'),
    ("shader", "R_EnvMap_InitProgram (p->program);", ";"),
    ("shader", "R_EnvMap_CreateFallback ();", ";"),
    ("rmain", "if (r_skychrome.value > 0.0f)\n", "if (r_skychrome.value >= 0.0f)\n"),
    ("rmain", "(R_GetPimpFlags (e, NULL) & XF_ENVMAP) != 0;", "(R_GetPimpFlags (e, NULL) & EF_GLOW) != 0;"),
    ("rmain", "paliashdr->gl_reflect_texturenum[skinnum][anim_env],",
     "paliashdr->gl_gloss_texturenum[skinnum][anim_env],"),
    ("rmain", "R_EnvMap_Wanted (clmodel, R_GetPimpFlags (e, NULL)))", "false)"),
    ("rmain", "|| R_EnvMap_AliasOn ());", ");"),
    ("rmain", "if (do_chrome || do_env) GL_ImmLMCoord2f", "if (do_chrome) GL_ImmLMCoord2f"),
    ("uniforms", "R_EnvMap_BindAlias ();", ";"),
    ("skin", "reflect = Mod_LoadReflectMap (path);", "reflect = 0;"),
    ("skin", "if (!r_materialmaps.integer || !EnvMap_MaskName", "if (!EnvMap_MaskName"),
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
                print(f"FAIL: mutant source `{old}` not in {FILES[k]}")
                survived += 1
                continue
            m = dict(src)
            m[k] = src[k].replace(old, new, 1)
            if not check(m):
                print(f"FAIL: mutant survived: {FILES[k]}: `{old}` -> `{new}`")
                survived += 1
        if survived:
            sys.exit(1)
        print(f"PASS cubemap chrome wiring, {len(MUTANTS)} mutants caught (#31)")
    else:
        print("PASS cubemap chrome wiring (#31)")


if __name__ == "__main__":
    main()
