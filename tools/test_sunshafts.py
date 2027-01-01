#!/usr/bin/env python3
"""Gate test + mutants for crepuscular rays / sun shafts (#1304 P2).

1. Compiles and runs engine/tests/sunshafts_math_test.c (-Wall -Wextra -Werror).
2. Verifies wiring invariants across ssunshaft_frag.glsl, gl_progid.h,
   gl_progid_refl.h, gl_shader.c, gl_postprocess.c, gl_rmain.c and gl_rsurf.c,
   and checks that every planted mutant fails.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "frag": "engine/shaders/ssunshaft_frag.glsl",
    "progid": "engine/h2shared/gl_progid.h",
    "refl": "engine/h2shared/gl_progid_refl.h",
    "shader": "engine/h2shared/gl_shader.c",
    "pp": "engine/h2shared/gl_postprocess.c",
    "rmain": "engine/hexen2/gl_rmain.c",
    "rsurf": "engine/hexen2/gl_rsurf.c",
}


def strip_c(s: str) -> str:
    s = re.sub(r"/\*.*?\*/", lambda m: " " * len(m.group(0)), s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


def squash(s: str) -> str:
    return re.sub(r"\s+", " ", s)


def body(code: str, head: str) -> str:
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
                return code[i : j + 1]
    return ""


def check(src: dict[str, str]) -> list[str]:
    errs: list[str] = []
    c = {k: squash(strip_c(v)) for k, v in src.items()}

    def need(text: str, what: str, where: str) -> None:
        if squash(what) not in text:
            errs.append(f"{where}: missing `{what}`")

    # Shader UBO and samplers.
    need(c["frag"], "FRAG_UBO(0) uniform SunShaftParams {", "ssunshaft_frag.glsl")
    for mem in ("u_ss0", "u_ss1", "u_ss2", "u_ss3"):
        need(c["frag"], f"highp vec4 {mem};", "ssunshaft_frag.glsl")
    need(c["frag"], "FRAG_TEX(0) uniform sampler2D u_scene;", "ssunshaft_frag.glsl")
    need(c["frag"], "FRAG_TEX(1) uniform sampler2D u_occ;", "ssunshaft_frag.glsl")

    # Program id, reflection row, and table row on every tier.
    need(c["progid"], "RPROG_SUNSHAFT,", "gl_progid.h")
    need(c["refl"], '{ "ssunshaft.frag", RPROG_REFL_FRAGMENT, 2, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
         "gl_progid_refl.h")
    need(c["shader"], '[RPROG_SUNSHAFT] = { "sunshaft", RPROG_LINK_PLAIN, { '
                      '{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" }, '
                      '{ PP_FRAG_HEADER, ssunshaft_frag, "ssunshaft.frag" } } },', "gl_shader.c")

    # Cvars default off and archived; registered in GL_PostProcess_Init.
    need(c["pp"], 'cvar_t r_sunshafts = {"r_sunshafts", "0", CVAR_ARCHIVE};', "gl_postprocess.c")
    need(c["pp"], "COMPILE_TIME_ASSERT(sunshaftparams_size, sizeof(sunshaft_params_t) == 64);", "gl_postprocess.c")
    need(body(c["pp"], r"static qboolean PP_SunShaftsOn \(void\)"),
         "return r_sunshafts.integer != 0 && sunshaft_prog != 0 && have_stencil;", "PP_SunShaftsOn")
    need(body(c["pp"], r"static qboolean PP_NeedsPostProcess \(void\)"),
         "if (PP_SunShaftsOn ()) return true;", "PP_NeedsPostProcess")

    init_sh = body(c["pp"], r"static void PP_InitSunShaftShader \(void\)")
    need(init_sh, "sunshaft_prog = R_Program_Create (RPROG_SUNSHAFT);", "PP_InitSunShaftShader")
    need(init_sh, 'R_ProgramSamplerUnit (sunshaft_prog, loc_scene, "u_scene", 0);', "PP_InitSunShaftShader")
    need(init_sh, 'R_ProgramSamplerUnit (sunshaft_prog, loc_occ, "u_occ", 1);', "PP_InitSunShaftShader")
    need(init_sh, 'RG_UniformBlockRegister ("SunShaftParams", &sunshaft_params, sizeof(sunshaft_params));',
         "PP_InitSunShaftShader")

    pp_init = body(c["pp"], r"void GL_PostProcess_Init \(void\)")
    need(pp_init, "Cvar_RegisterVariable(&r_sunshafts);", "GL_PostProcess_Init")
    need(pp_init, "Cvar_SetCallback(&r_sunshafts, PP_FormatChanged);", "GL_PostProcess_Init")

    pp_sd = body(c["pp"], r"void GL_PostProcess_Shutdown \(void\)")
    need(pp_sd, "if (sunshaft_prog) { glDeleteProgram_fp(sunshaft_prog); sunshaft_prog = 0; }",
         "GL_PostProcess_Shutdown")
    need(pp_sd, "if (sunshaft_ubo) { GL_ForgetBuffer(sunshaft_ubo); glDeleteBuffers_fp(1, &sunshaft_ubo); sunshaft_ubo = 0; }",
         "GL_PostProcess_Shutdown")

    end3d = body(c["pp"], r"void GL_PostProcess_End3D \(void\)")
    need(end3d, "sunshaft_done = PP_SunShaftsOn () && PP_SunShaftsPass (scene_tex);", "GL_PostProcess_End3D")
    need(end3d, "if (sunshaft_done) scene_tex = sunshaft_tex;", "GL_PostProcess_End3D")

    # Sky chain preserves stencil == 1 on non-skybox maps; opaque entities clear stencil to 0.
    chains = body(c["rsurf"], r"static void DrawTextureChains \(entity_t \*e\)")
    need(chains, "if (have_stencil) R_SetStencilFunc (GL_ALWAYS, 1, 0xFF); R_DrawSkyChain (s);",
         "DrawTextureChains sky stencil preserve")

    ents = body(c["rmain"], r"static void R_DrawEntitiesOnList \(void\)")
    need(ents, "qboolean sunshaft_occlude = have_stencil && GL_PostProcess_SunShaftsOn ();",
         "R_DrawEntitiesOnList sunshaft stencil clear")
    need(ents, "if (have_stencil && GL_PostProcess_SunShaftsOn ()) R_SetStencilTest (false);",
         "R_DrawEntitiesOnList stencil teardown")
    return errs


MUTANTS = [
    ("pp", '{"r_sunshafts", "0", CVAR_ARCHIVE}', '{"r_sunshafts", "1", CVAR_ARCHIVE}'),
    ("pp", "Cvar_RegisterVariable(&r_sunshafts);", ";"),
    ("pp", "Cvar_SetCallback(&r_sunshafts, PP_FormatChanged);", ";"),
    ("pp", "if (PP_SunShaftsOn ())\n\t\treturn true;", ""),
    ("pp", 'R_ProgramSamplerUnit (sunshaft_prog, loc_occ, "u_occ", 1);',
     'R_ProgramSamplerUnit (sunshaft_prog, loc_occ, "u_occ", 0);'),
    ("pp", 'RG_UniformBlockRegister ("SunShaftParams", &sunshaft_params, sizeof(sunshaft_params));', ";"),
    ("pp", "sunshaft_done = PP_SunShaftsOn () && PP_SunShaftsPass (scene_tex);", "sunshaft_done = false;"),
    ("pp", "if (sunshaft_done)\n\t\tscene_tex = sunshaft_tex;", ""),
    ("pp", "if (sunshaft_prog) { glDeleteProgram_fp(sunshaft_prog); sunshaft_prog = 0; }", ""),
    ("rsurf", "if (have_stencil)\n\t\t\t\t\tR_SetStencilFunc (GL_ALWAYS, 1, 0xFF);\n\t\t\t\tR_DrawSkyChain (s);",
     "R_DrawSkyChain (s);"),
    ("rmain", "qboolean sunshaft_occlude = have_stencil && GL_PostProcess_SunShaftsOn ();",
     "qboolean sunshaft_occlude = false;"),
    ("rmain", "if (have_stencil && GL_PostProcess_SunShaftsOn ())\n\t\tR_SetStencilTest (false);", ""),
    ("refl", '{ "ssunshaft.frag", RPROG_REFL_FRAGMENT, 2, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
     '{ "ssunshaft.frag", RPROG_REFL_FRAGMENT, 1, 0, 0, 0, 0, 1, { 0, 0, 0 } },'),
    ("shader", '{ PP_FRAG_HEADER, ssunshaft_frag, "ssunshaft.frag" }', '{ PP_FRAG_HEADER, sssr_frag, "sssr.frag" }'),
    ("frag", "FRAG_TEX(1) uniform sampler2D u_occ;", "FRAG_TEX(0) uniform sampler2D u_occ;"),
]


def run_c_unit_test() -> None:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "sunshafts_math_test"
        cmd = [
            cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'engine/h2shared'}",
            str(ROOT / "engine/tests/sunshafts_math_test.c"),
            "-o", str(exe), "-lm",
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)


def main() -> int:
    run_c_unit_test()
    src = {k: (ROOT / v).read_text() for k, v in FILES.items()}
    errs = check(src)
    if errs:
        for e in errs:
            print("FAIL:", e, file=sys.stderr)
        return 1
    if "--no-mutants" not in sys.argv:
        survived = 0
        for k, old, new in MUTANTS:
            if old not in src[k]:
                print(f"FAIL: mutant anchor not found in {FILES[k]}: {old!r}", file=sys.stderr)
                survived += 1
                continue
            mut = dict(src)
            mut[k] = src[k].replace(old, new, 1)
            if not check(mut):
                print(f"FAIL: mutant survived in {FILES[k]}: {old!r} -> {new!r}", file=sys.stderr)
                survived += 1
        if survived:
            return 1
    print(f"PASS sunshafts (#1304 P2): math unit tests + wiring ({len(MUTANTS)} mutants caught)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
