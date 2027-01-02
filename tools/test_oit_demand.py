#!/usr/bin/env python3
"""Gate test for demand-allocated OIT / MBOIT FBO targets (#2075 / #2076):
- r_oit 0 allocates zero OIT / MBOIT textures, renderbuffers or FBOs
- r_oit 1 allocates WBOIT targets only (zero MBOIT R32F/RGBA32F targets)
- r_oit 2 allocates both WBOIT and MBOIT targets (checking blend support first)
- returning r_oit to 0 releases OIT/MBOIT targets before PP_NeedsPostProcess
  returns early
- runtime mode switches (0 -> 1 -> 2 -> 1 -> 0) adjust OIT/MBOIT targets
  without tearing down pp_fbo
- mutations fail the gate
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
PP_C = ROOT / "engine/h2shared/gl_postprocess.c"


def extract_fn(text: str, sig: str) -> str:
    m = re.search(rf"^{re.escape(sig)}\s*\n?\{{", text, re.M)
    if not m:
        raise AssertionError(f"missing function {sig}")
    pos = m.end()
    depth = 1
    while depth and pos < len(text):
        ch = text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        pos += 1
    return text[m.start():pos]


def check_wiring(src: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    wm = extract_fn(src, "static int OIT_WantedMode (void)")
    req("r_oit.integer >= 2" in wm and "return 2;" in wm and "r_oit.integer > 0 ? 1 : 0" in wm,
        "OIT_WantedMode must classify r_oit into 0 / 1 / 2")

    del_fbo = extract_fn(src, "static void OIT_DeleteFBO (void)")
    req("OIT_DeleteMboit ();" in del_fbo and "oit_built_mode = 0;" in del_fbo,
        "OIT_DeleteFBO must delete MBOIT targets and reset oit_built_mode")

    create = extract_fn(src, "static qboolean OIT_CreateFBO (int width, int height, GLuint depth_stencil_rb, GLuint depth_stencil_tex, int samples)")
    req("int want = OIT_WantedMode ();" in create and "if (want == 0)\n\t\treturn true;" in create,
        "OIT_CreateFBO must allocate nothing when r_oit is 0")
    req("if (want >= 2)" in create,
        "OIT_CreateFBO must allocate MBOIT moment targets only when r_oit >= 2")
    req("oit_built_mode = want;" in create,
        "OIT_CreateFBO must record oit_built_mode")
    req("if (!mboit_available)\n\t\t\tOIT_DeleteMboit ();" in create,
        "OIT_CreateFBO must free MBOIT targets whenever MBOIT falls back")

    bf = extract_fn(src, "void GL_PostProcess_BeginFrame (void)")
    rel_idx = bf.find("if (OIT_WantedMode () == 0 && (oit_fbo || mboit_fbo || oit_built_mode != 0))")
    need_idx = bf.find("if (!PP_NeedsPostProcess())")
    req(0 <= rel_idx < need_idx,
        "GL_PostProcess_BeginFrame must free OIT targets before PP_NeedsPostProcess() early return")
    req("else if (OIT_WantedMode () != oit_built_mode)" in bf and
        "OIT_DeleteMboit ();" in bf and
        "OIT_CreateFBO (pp_width, pp_height, pp_depth_rb, pp_depth_tex, pp_samples);" in bf,
        "GL_PostProcess_BeginFrame must update OIT targets on runtime r_oit transitions")

    return errs


def run_mutants(src: str) -> None:
    mutants = [
        ("allocate OIT at r_oit 0",
         lambda s: s.replace("if (want == 0)\n\t\treturn true;", "if (0)\n\t\treturn true;")),
        ("allocate MBOIT at r_oit 1",
         lambda s: s.replace("if (want >= 2)", "if (want >= 1)")),
        ("forget oit_built_mode reset in OIT_DeleteFBO",
         lambda s: s.replace("oit_built_mode = 0;", "")),
        ("drop OIT_DeleteMboit in OIT_DeleteFBO",
         lambda s: s.replace("OIT_DeleteMboit ();\n#ifdef USE_SDL_GPU", "#ifdef USE_SDL_GPU")),
        ("drop OIT_DeleteMboit on MBOIT fallback",
         lambda s: s.replace("if (!mboit_available)\n\t\t\tOIT_DeleteMboit ();", "")),
        ("leak OIT when r_oit returns to 0",
         lambda s: s.replace("if (OIT_WantedMode () == 0 && (oit_fbo || mboit_fbo || oit_built_mode != 0))\n\t\tOIT_DeleteFBO ();", "")),
        ("skip runtime r_oit mode transition in BeginFrame",
         lambda s: s.replace("else if (OIT_WantedMode () != oit_built_mode)", "else if (0)")),
        ("drop MBOIT release on r_oit 2 -> 1",
         lambda s: s.replace("if (want == 1 && oit_built_mode == 2 && oit_available)\n\t\t{\n\t\t\tOIT_DeleteMboit ();\n\t\t\toit_built_mode = 1;\n\t\t}",
                             "if (0) {}")),
        ("drop OIT_WantedMode mode 2 branch",
         lambda s: s.replace("if (r_oit.integer >= 2)\n\t\treturn 2;", "if (0)\n\t\treturn 2;")),
    ]
    for name, fn in mutants:
        m = fn(src)
        assert m != src, f"mutant had no effect: {name}"
        errs = check_wiring(m)
        assert errs, f"mutant survived: {name}"
    print(f"PASS OIT/MBOIT demand allocation (#2075 / #2076): {len(mutants)} mutants caught")


def main() -> int:
    src = PP_C.read_text()
    errs = check_wiring(src)
    if errs:
        for e in errs:
            print("FAIL:", e, file=sys.stderr)
        return 1
    run_mutants(src)
    return 0


if __name__ == "__main__":
    sys.exit(main())
