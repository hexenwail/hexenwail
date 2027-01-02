#!/usr/bin/env python3
"""Gate test for configurable post-process shaders under r_postprocshader (#1304 P3):
- compiles and runs engine/tests/postprocshader_test.c against gl_postprocshader.h
- verifies r_postprocshader / r_postprocshader_strength cvars, commands, callback,
  PP_NeedsPostProcess gate, PpParams i0[2..3] writes, and ApplyPostProcShader
  handling all 10 modes in spp_frag.glsl
- verifies targeted mutations fail the gate
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PP_C = ROOT / "engine/h2shared/gl_postprocess.c"
SPP_F = ROOT / "engine/shaders/spp_frag.glsl"
TEST_C = ROOT / "engine/tests/postprocshader_test.c"


def check_wiring(pp_c: str, spp_f: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    req('#include "gl_postprocshader.h"' in pp_c, "gl_postprocess.c must include gl_postprocshader.h")
    req('static cvar_t\tr_postprocshader = {"r_postprocshader", "", CVAR_ARCHIVE};' in pp_c,
        "r_postprocshader must default to empty string and be CVAR_ARCHIVE")
    req('static cvar_t\tr_postprocshader_strength = {"r_postprocshader_strength", "1", CVAR_ARCHIVE};' in pp_c,
        "r_postprocshader_strength must default to 1 and be CVAR_ARCHIVE")
    req("Cvar_RegisterVariable(&r_postprocshader);" in pp_c,
        "GL_PostProcess_Init must register r_postprocshader")
    req("Cvar_RegisterVariable(&r_postprocshader_strength);" in pp_c,
        "GL_PostProcess_Init must register r_postprocshader_strength")
    req("Cvar_SetCallback(&r_postprocshader, PP_PostProcShaderChanged);" in pp_c,
        "GL_PostProcess_Init must install PP_PostProcShaderChanged callback")
    req('Cmd_AddCommand ("r_postprocshader_list", PP_PostProcShaderList_f);' in pp_c,
        "GL_PostProcess_Init must register r_postprocshader_list")
    req('Cmd_AddCommand ("r_postprocshader_reload", PP_PostProcShaderReload_f);' in pp_c,
        "GL_PostProcess_Init must register r_postprocshader_reload")
    req("if (PP_PostProcShaderActive ())\n\t\treturn true;" in pp_c,
        "PP_NeedsPostProcess must wake when PP_PostProcShaderActive() is true")
    req("pp_params.i0[2] = (int)pp_custom_preset.mode;\t/* postproc_mode */" in pp_c,
        "GL_PostProcess_EndFrame must write postproc_mode into pp_params.i0[2]")
    req("pp_params.i0[3] = PP_ShaderPackStrength (pps);\t/* postproc_strength */" in pp_c,
        "GL_PostProcess_EndFrame must write postproc_strength into pp_params.i0[3]")
    req("pp_params.i0[2] = 0;\t\t\t/* postproc_mode */" in pp_c and
        "pp_params.i0[3] = 0;\t\t\t/* postproc_strength */" in pp_c,
        "PP_BlitWith3DEffects and off branch must zero postproc_mode and postproc_strength")

    req("#define postproc_mode\tpp_i0.z" in spp_f, "spp_frag.glsl must alias postproc_mode to pp_i0.z")
    req("#define postproc_strength pp_i0.w" in spp_f, "spp_frag.glsl must alias postproc_strength to pp_i0.w")
    req("if (postproc_mode > 0 && postproc_strength > 0)" in spp_f,
        "spp_frag.glsl must gate ApplyPostProcShader on mode and strength")
    for mode in range(1, 11):
        req(f"mode == {mode}" in spp_f, f"spp_frag.glsl ApplyPostProcShader missing mode == {mode}")

    return errs


def run_unit_test() -> None:
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="ppshader_test.") as td:
        exe = Path(td) / "postprocshader_test"
        subprocess.run(
            [cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'engine/h2shared'}",
             str(TEST_C), "-lm", "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def run_mutants(pp_c: str, spp_f: str) -> None:
    mutants = [
        ("non-empty default r_postprocshader", "pp",
         lambda s: s.replace('{"r_postprocshader", "", CVAR_ARCHIVE}', '{"r_postprocshader", "sepia", CVAR_ARCHIVE}')),
        ("drop r_postprocshader registration", "pp",
         lambda s: s.replace("Cvar_RegisterVariable(&r_postprocshader);", "")),
        ("drop r_postprocshader_strength registration", "pp",
         lambda s: s.replace("Cvar_RegisterVariable(&r_postprocshader_strength);", "")),
        ("drop callback registration", "pp",
         lambda s: s.replace("Cvar_SetCallback(&r_postprocshader, PP_PostProcShaderChanged);", "")),
        ("drop list command", "pp",
         lambda s: s.replace('Cmd_AddCommand ("r_postprocshader_list", PP_PostProcShaderList_f);', "")),
        ("drop reload command", "pp",
         lambda s: s.replace('Cmd_AddCommand ("r_postprocshader_reload", PP_PostProcShaderReload_f);', "")),
        ("drop PP_NeedsPostProcess gate", "pp",
         lambda s: s.replace("if (PP_PostProcShaderActive ())\n\t\treturn true;", "")),
        ("drop EndFrame mode write", "pp",
         lambda s: s.replace("pp_params.i0[2] = (int)pp_custom_preset.mode;\t/* postproc_mode */", "")),
        ("drop EndFrame strength write", "pp",
         lambda s: s.replace("pp_params.i0[3] = PP_ShaderPackStrength (pps);\t/* postproc_strength */", "")),
        ("drop spp_frag gate", "spp",
         lambda s: s.replace("if (postproc_mode > 0 && postproc_strength > 0)", "if (false)")),
        ("drop sepia mode branch", "spp",
         lambda s: s.replace("else if (mode == 2)", "else if (mode == 99)")),
        ("drop nightvision mode branch", "spp",
         lambda s: s.replace("else if (mode == 10)", "else if (mode == 99)")),
    ]
    for name, which, fn in mutants:
        p, f = pp_c, spp_f
        if which == "pp":
            p = fn(p)
            assert p != pp_c, f"mutant {name!r} was a no-op"
        else:
            f = fn(f)
            assert f != spp_f, f"mutant {name!r} was a no-op"
        errs = check_wiring(p, f)
        if not errs:
            raise AssertionError(f"mutant {name!r} escaped check_wiring")
    print(f"test_postprocshader: all {len(mutants)} wiring mutants caught")


def main() -> int:
    run_unit_test()
    pp_c = PP_C.read_text(encoding="utf-8")
    spp_f = SPP_F.read_text(encoding="utf-8")
    errs = check_wiring(pp_c, spp_f)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1
    run_mutants(pp_c, spp_f)
    print("test_postprocshader: unit and wiring checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
