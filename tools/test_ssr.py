#!/usr/bin/env python3
"""Gate test + mutants for screen-space reflections (#200).

1. Compiles and runs engine/tests/ssr_math_test.c (-Wall -Wextra -Werror).
2. Verifies wiring invariants across sssr_frag.glsl, gl_progid.h,
   gl_progid_refl.h, gl_shader.c, gl_postprocess.c and gl_rmain.c, and checks
   that every planted mutant fails.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "frag": "engine/shaders/sssr_frag.glsl",
    "progid": "engine/h2shared/gl_progid.h",
    "refl": "engine/h2shared/gl_progid_refl.h",
    "shader": "engine/h2shared/gl_shader.c",
    "pp": "engine/h2shared/gl_postprocess.c",
    "rmain": "engine/hexen2/gl_rmain.c",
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
    need(c["frag"], "FRAG_UBO(0) uniform SsrParams {", "sssr_frag.glsl")
    for mem in ("u_ssr0", "u_ssr1", "u_ssr2", "u_ssr3", "u_ssr4"):
        need(c["frag"], f"highp vec4 {mem};", "sssr_frag.glsl")
    need(c["frag"], "FRAG_TEX(0) uniform sampler2D u_scene;", "sssr_frag.glsl")
    need(c["frag"], "FRAG_TEX(1) uniform highp sampler2D u_depth;", "sssr_frag.glsl")

    # Program id, reflection row, and table row on every tier.
    need(c["progid"], "RPROG_SSR,", "gl_progid.h")
    need(c["refl"], '{ "sssr.frag", RPROG_REFL_FRAGMENT, 2, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
         "gl_progid_refl.h")
    need(c["shader"], '[RPROG_SSR] = { "ssr", RPROG_LINK_PLAIN, { '
                      '{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" }, '
                      '{ PP_FRAG_HEADER, sssr_frag, "sssr.frag" } } },', "gl_shader.c")

    # Cvars default off and archived; registered in GL_PostProcess_Init.
    need(c["pp"], 'cvar_t r_ssr = {"r_ssr", "0", CVAR_ARCHIVE};', "gl_postprocess.c")
    need(c["pp"], "COMPILE_TIME_ASSERT(ssrparams_size, sizeof(ssr_params_t) == 80);", "gl_postprocess.c")
    need(body(c["pp"], r"static qboolean PP_SsrOn \(void\)"),
         "return r_ssr.integer != 0 && ssr_prog != 0;", "PP_SsrOn")
    need(body(c["pp"], r"static qboolean PP_NeedsPostProcess \(void\)"),
         "if (PP_SsrOn ()) return true;", "PP_NeedsPostProcess")

    init_sh = body(c["pp"], r"static void PP_InitSsrShader \(void\)")
    need(init_sh, "ssr_prog = R_Program_Create (RPROG_SSR);", "PP_InitSsrShader")
    need(init_sh, 'R_ProgramSamplerUnit (ssr_prog, loc_scene, "u_scene", 0);', "PP_InitSsrShader")
    need(init_sh, 'R_ProgramSamplerUnit (ssr_prog, loc_depth, "u_depth", 1);', "PP_InitSsrShader")
    need(init_sh, 'RG_UniformBlockRegister ("SsrParams", &ssr_params, sizeof(ssr_params));', "PP_InitSsrShader")

    pp_init = body(c["pp"], r"void GL_PostProcess_Init \(void\)")
    need(pp_init, "Cvar_RegisterVariable(&r_ssr);", "GL_PostProcess_Init")
    need(pp_init, "Cvar_SetCallback(&r_ssr, PP_FormatChanged);", "GL_PostProcess_Init")

    pp_sd = body(c["pp"], r"void GL_PostProcess_Shutdown \(void\)")
    need(pp_sd, "if (ssr_prog) { R_DeleteProgram(ssr_prog); ssr_prog = 0; }", "GL_PostProcess_Shutdown")
    need(pp_sd, "if (ssr_ubo) { GL_ForgetBuffer(ssr_ubo); glDeleteBuffers_fp(1, &ssr_ubo); ssr_ubo = 0; }",
         "GL_PostProcess_Shutdown")

    end3d = body(c["pp"], r"void GL_PostProcess_End3D \(void\)")
    need(end3d, "ssr_done = PP_SsrOn () && PP_SsrPass (scene_tex);", "GL_PostProcess_End3D")
    need(end3d, "if (ssr_done) scene_tex = ssr_tex;", "GL_PostProcess_End3D")

    ssr_pass = body(c["pp"], r"static qboolean PP_SsrPass \(GLuint src_color_tex\)")
    need(ssr_pass, "if (pp_samples > 1) { #ifdef USE_SDL_GPU if (R_GPU ()) return false; #endif",
         "PP_SsrPass MSAA -gpu guard")
    need(ssr_pass, "#ifdef USE_SDL_GPU if (R_GPU () && !RG_DepthSampled ()) return false; #endif",
         "PP_SsrPass RG_DepthSampled -gpu guard")
    i_guard = ssr_pass.find("if (R_GPU () && !RG_DepthSampled ()) return false;")
    i_bind = ssr_pass.find("R_BindTextureSlot (1, depth);")
    if i_guard >= 0 and i_bind >= 0 and i_guard > i_bind:
        errs.append("PP_SsrPass: RG_DepthSampled guard must precede R_BindTextureSlot (1, depth)")

    # Main 3D view feeds projection + world_mv (never mirror / water / envmap).
    setup = body(c["rmain"], r"static void R_SetupGL \(void\)")
    need(setup, "if (!mirror && !r_waterpass && !r_envmap)", "R_SetupGL SSR view guard")
    need(setup, "GL_PostProcess_SetSsrView (ssr_proj, r_world_matrix);", "R_SetupGL SSR view")
    return errs


MUTANTS = [
    ("pp", '{"r_ssr", "0", CVAR_ARCHIVE}', '{"r_ssr", "1", CVAR_ARCHIVE}'),
    ("pp", "Cvar_RegisterVariable(&r_ssr);", ";"),
    ("pp", "Cvar_SetCallback(&r_ssr, PP_FormatChanged);", ";"),
    ("pp", "if (PP_SsrOn ())\n\t\treturn true;", ""),
    ("pp", 'R_ProgramSamplerUnit (ssr_prog, loc_depth, "u_depth", 1);',
     'R_ProgramSamplerUnit (ssr_prog, loc_depth, "u_depth", 0);'),
    ("pp", 'RG_UniformBlockRegister ("SsrParams", &ssr_params, sizeof(ssr_params));', ";"),
    ("pp", "ssr_done = PP_SsrOn () && PP_SsrPass (scene_tex);", "ssr_done = false;"),
    ("pp", "if (ssr_done)\n\t\tscene_tex = ssr_tex;", ""),
    ("pp", "if (ssr_prog) { R_DeleteProgram(ssr_prog); ssr_prog = 0; }", ""),
    ("pp",
     "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"
     "#ifdef USE_SDL_GPU\n\tif (R_GPU () && !RG_DepthSampled ())\n\t\treturn false;\n#endif\n",
     "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"),
    ("pp",
     "\tif (pp_samples > 1)\n\t{\n#ifdef USE_SDL_GPU\n\t\tif (R_GPU ())\n\t\t\treturn false;\n#endif\n\t\tif (!ssr_depth_fbo)",
     "\tif (pp_samples > 1)\n\t{\n\t\tif (!ssr_depth_fbo)"),
    ("rmain", "if (!mirror && !r_waterpass && !r_envmap)", "if (!mirror)"),
    ("rmain", "GL_PostProcess_SetSsrView (ssr_proj, r_world_matrix);", ";"),
    ("refl", '{ "sssr.frag", RPROG_REFL_FRAGMENT, 2, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
     '{ "sssr.frag", RPROG_REFL_FRAGMENT, 1, 0, 0, 0, 0, 1, { 0, 0, 0 } },'),
    ("shader", '{ PP_FRAG_HEADER, sssr_frag, "sssr.frag" }', '{ PP_FRAG_HEADER, sdof_frag, "sdof.frag" }'),
    ("frag", "FRAG_TEX(1) uniform highp sampler2D u_depth;", "FRAG_TEX(0) uniform highp sampler2D u_depth;"),
]


def run_c_unit_test() -> None:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "ssr_math_test"
        cmd = [
            cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'engine/h2shared'}",
            str(ROOT / "engine/tests/ssr_math_test.c"),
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
        print(f"PASS screen-space reflections (#200); {len(MUTANTS)} mutants caught")
    else:
        print("PASS screen-space reflections (#200)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
