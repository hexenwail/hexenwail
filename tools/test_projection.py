#!/usr/bin/env python3
"""Gate test + mutants for wide-FOV cubemap projections (#1304 P4).

1. Compiles and runs engine/tests/projection_math_test.c (-Wall -Wextra -Werror).
2. Verifies wiring invariants across sprojection_frag.glsl, gl_progid.h,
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
    "frag": "engine/shaders/sprojection_frag.glsl",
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

    # Shader UBO and cubemap sampler.
    need(c["frag"], "FRAG_UBO(0) uniform ProjParams {", "sprojection_frag.glsl")
    for mem in ("u_pr0", "u_pr1", "u_pr2", "u_pr3"):
        need(c["frag"], f"highp vec4 {mem};", "sprojection_frag.glsl")
    need(c["frag"], "FRAG_TEX(0) uniform samplerCube u_projcube;", "sprojection_frag.glsl")

    # Program id, reflection row, and table row on every tier.
    need(c["progid"], "RPROG_PROJECTION,", "gl_progid.h")
    need(c["refl"], '{ "sprojection.frag", RPROG_REFL_FRAGMENT, 1, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
         "gl_progid_refl.h")
    need(c["shader"], '[RPROG_PROJECTION] = { "projection", RPROG_LINK_PLAIN, { '
                      '{ PP_VERT_HEADER, sbloom_vert, "sbloom.vert" }, '
                      '{ PP_FRAG_HEADER, sprojection_frag, "sprojection.frag" } } },', "gl_shader.c")

    # Cvars default off and archived; registered in GL_PostProcess_Init.
    need(c["pp"], 'cvar_t r_projection = {"r_projection", "0", CVAR_ARCHIVE};', "gl_postprocess.c")
    need(c["pp"], 'cvar_t ffov = {"ffov", "120", CVAR_ARCHIVE};', "gl_postprocess.c")
    need(c["pp"], "COMPILE_TIME_ASSERT(projparams_size, sizeof(proj_params_t) == 64);", "gl_postprocess.c")
    need(body(c["pp"], r"static qboolean PP_ProjectionOn \(void\)"),
         "return PROJ_ClampMode (r_projection.integer) != PROJ_RECTILINEAR && proj_prog != 0;",
         "PP_ProjectionOn")
    need(body(c["pp"], r"static qboolean PP_NeedsPostProcess \(void\)"),
         "if (PP_ProjectionOn ()) return true;", "PP_NeedsPostProcess")

    init_sh = body(c["pp"], r"static void PP_InitProjectionShader \(void\)")
    need(init_sh, "proj_prog = R_Program_Create (RPROG_PROJECTION);", "PP_InitProjectionShader")
    need(init_sh, 'R_ProgramSamplerUnit (proj_prog, loc_cube, "u_projcube", 0);', "PP_InitProjectionShader")
    need(init_sh, 'RG_UniformBlockRegister ("ProjParams", &proj_params, sizeof(proj_params));',
         "PP_InitProjectionShader")

    pp_init = body(c["pp"], r"void GL_PostProcess_Init \(void\)")
    need(pp_init, "Cvar_RegisterVariable(&r_projection);", "GL_PostProcess_Init")
    need(pp_init, "Cvar_RegisterVariable(&ffov);", "GL_PostProcess_Init")
    need(pp_init, "Cvar_SetCallback(&r_projection, PP_FormatChanged);", "GL_PostProcess_Init")

    pp_sd = body(c["pp"], r"void GL_PostProcess_Shutdown \(void\)")
    need(pp_sd, "if (proj_prog) { glDeleteProgram_fp(proj_prog); proj_prog = 0; }",
         "GL_PostProcess_Shutdown")
    need(pp_sd, "if (proj_ubo) { GL_ForgetBuffer(proj_ubo); glDeleteBuffers_fp(1, &proj_ubo); proj_ubo = 0; }",
         "GL_PostProcess_Shutdown")

    end3d = body(c["pp"], r"void GL_PostProcess_End3D \(void\)")
    need(end3d, "proj_done = PP_ProjectionOn () && PP_ProjectionPass ();", "GL_PostProcess_End3D")
    need(end3d, "if (proj_done) scene_tex = proj_tex;", "GL_PostProcess_End3D")

    cap = body(c["rmain"], r"static qboolean R_Projection_Capture \(void\)")
    need(cap, "GL_PostProcess_ProjectionActive ()", "R_Projection_Capture active check")
    need(cap, "GL_PostProcess_ProjectionBegin (&size)", "R_Projection_Capture begin")
    need(cap, "EnvMap_DynFaceAngles (face, r_refdef.viewangles);", "R_Projection_Capture face angles")
    need(cap, "GL_PostProcess_ProjectionEnd (saved.forward, saved.right, saved.up);", "R_Projection_Capture end")
    return errs


MUTANTS = [
    ("pp", '{"r_projection", "0", CVAR_ARCHIVE}', '{"r_projection", "1", CVAR_ARCHIVE}'),
    ("pp", "Cvar_RegisterVariable(&r_projection);", ";"),
    ("pp", "Cvar_RegisterVariable(&ffov);", ";"),
    ("pp", "Cvar_SetCallback(&r_projection, PP_FormatChanged);", ";"),
    ("pp", "if (PP_ProjectionOn ())\n\t\treturn true;", ""),
    ("pp", 'R_ProgramSamplerUnit (proj_prog, loc_cube, "u_projcube", 0);',
     'R_ProgramSamplerUnit (proj_prog, loc_cube, "u_projcube", 1);'),
    ("pp", 'RG_UniformBlockRegister ("ProjParams", &proj_params, sizeof(proj_params));', ";"),
    ("pp", "proj_done = PP_ProjectionOn () && PP_ProjectionPass ();", "proj_done = false;"),
    ("pp", "if (proj_done)\n\t\tscene_tex = proj_tex;", ""),
    ("pp", "if (proj_prog) { glDeleteProgram_fp(proj_prog); proj_prog = 0; }", ""),
    ("rmain", "EnvMap_DynFaceAngles (face, r_refdef.viewangles);", ";"),
    ("rmain", "GL_PostProcess_ProjectionEnd (saved.forward, saved.right, saved.up);", ";"),
    ("refl", '{ "sprojection.frag", RPROG_REFL_FRAGMENT, 1, 0, 0, 0, 0, 1, { 0, 0, 0 } },',
     '{ "sprojection.frag", RPROG_REFL_FRAGMENT, 2, 0, 0, 0, 0, 1, { 0, 0, 0 } },'),
    ("shader", '{ PP_FRAG_HEADER, sprojection_frag, "sprojection.frag" }',
     '{ PP_FRAG_HEADER, sssr_frag, "sssr.frag" }'),
    ("frag", "FRAG_TEX(0) uniform samplerCube u_projcube;", "FRAG_TEX(1) uniform samplerCube u_projcube;"),
]


def run_c_unit_test() -> None:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "projection_math_test"
        cmd = [
            cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'engine/h2shared'}",
            str(ROOT / "engine/tests/projection_math_test.c"),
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
    print(f"PASS projection (#1304 P4): math unit tests + wiring ({len(MUTANTS)} mutants caught)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
