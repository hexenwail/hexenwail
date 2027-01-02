#!/usr/bin/env python3
"""Gate test for WEBSOFT gl_overbright_models parity (#12):
- compiles and runs engine/tests/soft_overbright_models_test.c under strict C99
  (-std=c99 -Wall -Wextra -Werror -pedantic) plus ASan/UBSan when available
- pins wiring across soft_alias_light.h, r_main.c, r_soft_web.c, and menu.c
  (including the cl.light_level pre-overbright [0, 128] invariant and
  #ifdef WEBSOFT guard)
- verifies C-logic mutants on soft_alias_light.h fail the unit test
- verifies wiring mutants fail the static wiring check
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOFT_LIGHT_H = ROOT / "engine/h2shared/soft_alias_light.h"
R_MAIN_C = ROOT / "engine/hexen2/r_main.c"
R_SOFT_WEB = ROOT / "engine/hexen2/r_soft_web.c"
MENU_C = ROOT / "engine/hexen2/menu.c"
UNIT_TEST_C = ROOT / "engine/tests/soft_overbright_models_test.c"

COMMENT_RE = re.compile(r"//.*?$|/\*.*?\*/", re.MULTILINE | re.DOTALL)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub(lambda m: "".join("\n" if ch == "\n" else " " for ch in m.group(0)), text)


def extract_fn(text: str, sig_re: str) -> str:
    m = re.search(sig_re + r"\s*\{", text, re.M)
    if not m:
        raise AssertionError(f"missing function matching {sig_re}")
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


def find_cc() -> str:
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler to build soft_overbright_models_test.c")
    return cc


def compile_and_run_c(cc: str, include_dir: Path, sanitizers: bool) -> subprocess.CompletedProcess:
    with tempfile.TemporaryDirectory() as td:
        exe = Path(td) / "soft_overbright_models_test"
        cmd = [
            cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
            f"-I{include_dir}", str(UNIT_TEST_C), "-o", str(exe),
        ]
        if sanitizers:
            cmd.insert(2, "-fsanitize=address,undefined")
            cmd.insert(3, "-fno-omit-frame-pointer")
        comp = subprocess.run(cmd, capture_output=True, text=True)
        if comp.returncode != 0:
            return comp
        return subprocess.run([str(exe)], capture_output=True, text=True)


def check_wiring(files: dict[str, str]) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    # 1. engine/h2shared/soft_alias_light.h
    light_h = strip_comments(files["engine/h2shared/soft_alias_light.h"])
    req("Soft_ApplyModelOverbright" in light_h,
        "soft_alias_light.h must define Soft_ApplyModelOverbright")

    # 2. engine/hexen2/r_main.c
    r_main = strip_comments(files["engine/hexen2/r_main.c"])
    req('#include "soft_alias_light.h"' in r_main,
        'r_main.c must include "soft_alias_light.h"')

    try:
        prep = extract_fn(r_main, r"^static void R_PrepareAlias \(aliaslights_t \*lights\)")
    except AssertionError:
        errs.append("r_main.c: missing R_PrepareAlias")
        prep = ""
    if prep:
        req("192 - lighting.ambientlight" not in prep,
            "R_PrepareAlias must not keep the hardcoded 192 clamp")
        req(re.search(
            r"#ifdef\s+WEBSOFT\s+"
            r"Soft_ApplyModelOverbright\s*\(\s*gl_overbright_models\.integer\s*,\s*"
            r"&lighting\.ambientlight\s*,\s*&lighting\.shadelight\s*\)\s*;\s*"
            r"#else\s+"
            r"Soft_ApplyModelOverbright\s*\(\s*0\s*,\s*"
            r"&lighting\.ambientlight\s*,\s*&lighting\.shadelight\s*\)\s*;\s*"
            r"#endif", prep, re.S) is not None,
            "R_PrepareAlias must call Soft_ApplyModelOverbright with #ifdef WEBSOFT guard")

    try:
        vm = extract_fn(r_main, r"^static void R_DrawViewModel \(void\)")
    except AssertionError:
        errs.append("r_main.c: missing R_DrawViewModel")
        vm = ""
    if vm:
        req("192 - r_viewlighting.ambientlight" not in vm,
            "R_DrawViewModel must not keep the hardcoded 192 clamp")
        apply_m = re.search(
            r"#ifdef\s+WEBSOFT\s+"
            r"Soft_ApplyModelOverbright\s*\(\s*gl_overbright_models\.integer\s*,\s*"
            r"&r_viewlighting\.ambientlight\s*,\s*&r_viewlighting\.shadelight\s*\)\s*;\s*"
            r"#else\s+"
            r"Soft_ApplyModelOverbright\s*\(\s*0\s*,\s*"
            r"&r_viewlighting\.ambientlight\s*,\s*&r_viewlighting\.shadelight\s*\)\s*;\s*"
            r"#endif", vm, re.S)
        req(apply_m is not None,
            "R_DrawViewModel must call Soft_ApplyModelOverbright with #ifdef WEBSOFT guard")
        ll_m = re.search(
            r"if\s*\(\s*r_viewlighting\.ambientlight\s*>\s*128\s*\)\s*"
            r"cl\.light_level\s*=\s*128\s*;\s*"
            r"else\s+if\s*\(\s*r_viewlighting\.ambientlight\s*<\s*0\s*\)\s*"
            r"cl\.light_level\s*=\s*0\s*;\s*"
            r"else\s+"
            r"cl\.light_level\s*=\s*r_viewlighting\.ambientlight\s*;", vm, re.S)
        req(ll_m is not None,
            "R_DrawViewModel must clamp cl.light_level to [0, 128] from pre-overbright ambientlight")
        if apply_m and ll_m:
            req(ll_m.end() <= apply_m.start(),
                "R_DrawViewModel must compute cl.light_level BEFORE Soft_ApplyModelOverbright")

    # 3. engine/hexen2/r_soft_web.c
    r_soft_raw = files["engine/hexen2/r_soft_web.c"]
    r_soft = strip_comments(r_soft_raw)
    cvar_re = re.compile(
        r'\bcvar_t\s+gl_overbright_models\s*=\s*\{\s*"gl_overbright_models"\s*,\s*"1"\s*,\s*CVAR_ARCHIVE\s*\}\s*;'
    )
    cvar_m = cvar_re.search(r_soft_raw)
    req(cvar_m is not None,
        'r_soft_web.c must define gl_overbright_models = {"gl_overbright_models", "1", CVAR_ARCHIVE}')
    gpu_marker = r_soft_raw.find("/* --- GPU-only knobs:")
    req(gpu_marker != -1, "r_soft_web.c missing GPU-only knobs block marker")
    if cvar_m and gpu_marker != -1:
        req(cvar_m.start() < gpu_marker,
            "r_soft_web.c must place gl_overbright_models in the software-read block before GPU-only knobs")
    try:
        init_cvars = extract_fn(r_soft, r"^void R_SoftWebInitCvars \(void\)")
    except AssertionError:
        errs.append("r_soft_web.c: missing R_SoftWebInitCvars")
        init_cvars = ""
    if init_cvars:
        req("Cvar_RegisterVariable (&gl_overbright_models);" in init_cvars,
            "R_SoftWebInitCvars must register gl_overbright_models")

    # 4. engine/hexen2/menu.c
    menu_raw = files["engine/hexen2/menu.c"]
    try:
        is_skip_raw = extract_fn(menu_raw, r"^static qboolean M_Graphics_IsSkip \(int i\)")
    except AssertionError:
        errs.append("menu.c: missing M_Graphics_IsSkip")
        is_skip_raw = ""
    if is_skip_raw:
        arm = re.search(r"#if\s+defined\(WEBSOFT\)(.*?)#endif", is_skip_raw, re.S)
        req(arm is not None, "M_Graphics_IsSkip must have a #if defined(WEBSOFT) arm")
        if arm:
            arm_code = strip_comments(arm.group(1))
            req("case GFX_OVERBRIGHT:" not in arm_code,
                "M_Graphics_IsSkip must NOT hide GFX_OVERBRIGHT under WEBSOFT")
            soft_ok = re.search(r"soft-ok:(.*?)(?:\n\s*\*\s*\n|\*/)", arm.group(1), re.S)
            req(soft_ok is not None and "GFX_OVERBRIGHT" in soft_ok.group(1),
                "M_Graphics_IsSkip must list GFX_OVERBRIGHT in soft-ok:")

    return errs


def run_c_logic_mutants(cc: str, header_text: str) -> int:
    mutants: list[tuple[str, str, str]] = [
        ("mode 0 lifts ambient cap to 255",
         "if (a > 128)\n\t\t\ta = 128;",
         "if (a > 255)\n\t\t\ta = 255;"),
        ("mode 0 lifts sum cap from 192 to 255",
         "if (s > 192 - a)\n\t\t\ts = 192 - a;",
         "if (s > 255 - a)\n\t\t\ts = 255 - a;"),
        ("mode 0 drops negative ambient clamp",
         "if (a < 0)\n\t\t\ta = 0;\n\t\tif (s < 0)\n\t\t\ts = 0;",
         "if (s < 0)\n\t\t\ts = 0;"),
        ("mode 1 falls back to mode 0",
         "else if (mode == 1)",
         "else if (mode == 999)"),
        ("mode 1 drops ambient 255 clamp",
         "else if (a > 255)\n\t\t\ta = 255;",
         "else if (a > 512)\n\t\t\ta = 512;"),
        ("mode 1 drops shade 255 clamp",
         "else if (s > 255)\n\t\t\ts = 255;",
         "else if (s > 512)\n\t\t\ts = 512;"),
        ("mode 2 fails to double ambient",
         "else\n\t\t\ta *= 2;",
         "else\n\t\t\ta += 0;"),
        ("mode 2 fails to double shade",
         "else\n\t\t\ts *= 2;",
         "else\n\t\t\ts += 0;"),
        ("mode 2 off-by-one clamp at 127 (ambient)",
         "else if (a >= 128)\n\t\t\ta = 255;",
         "else if (a >= 127)\n\t\t\ta = 255;"),
        ("mode 2 off-by-one clamp at 127 (shade)",
         "else if (s >= 128)\n\t\t\ts = 255;",
         "else if (s >= 127)\n\t\t\ts = 255;"),
    ]

    for desc, old, new in mutants:
        if old not in header_text:
            raise AssertionError(f"C mutant anchor missing: {desc}")
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / "soft_alias_light.h").write_text(header_text.replace(old, new, 1))
            res = compile_and_run_c(cc, Path(td), sanitizers=False)
            if res.returncode == 0:
                raise AssertionError(f"C logic mutant escaped unit test: {desc}")
    return len(mutants)


def run_wiring_mutants(files: dict[str, str]) -> int:
    mutants: list[tuple[str, str, str, str]] = [
        ("engine/hexen2/r_main.c", "R_PrepareAlias drops Soft_ApplyModelOverbright",
         "Soft_ApplyModelOverbright (gl_overbright_models.integer,\n\t\t\t&lighting.ambientlight, &lighting.shadelight);",
         "Soft_ApplyModelOverbright (0,\n\t\t\t&lighting.ambientlight, &lighting.shadelight);"),
        ("engine/hexen2/r_main.c", "R_DrawViewModel drops Soft_ApplyModelOverbright",
         "Soft_ApplyModelOverbright (gl_overbright_models.integer,\n\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);",
         "Soft_ApplyModelOverbright (0,\n\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);"),
        ("engine/hexen2/r_main.c", "R_DrawViewModel computes cl.light_level after overbright",
         "\tif (r_viewlighting.ambientlight > 128)\n"
         "\t\tcl.light_level = 128;\n"
         "\telse if (r_viewlighting.ambientlight < 0)\n"
         "\t\tcl.light_level = 0;\n"
         "\telse\n"
         "\t\tcl.light_level = r_viewlighting.ambientlight;\n\n"
         "#ifdef WEBSOFT\n"
         "\tSoft_ApplyModelOverbright (gl_overbright_models.integer,\n"
         "\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);\n"
         "#else\n"
         "\tSoft_ApplyModelOverbright (0,\n"
         "\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);\n"
         "#endif",
         "#ifdef WEBSOFT\n"
         "\tSoft_ApplyModelOverbright (gl_overbright_models.integer,\n"
         "\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);\n"
         "#else\n"
         "\tSoft_ApplyModelOverbright (0,\n"
         "\t\t&r_viewlighting.ambientlight, &r_viewlighting.shadelight);\n"
         "#endif\n\n"
         "\tif (r_viewlighting.ambientlight > 128)\n"
         "\t\tcl.light_level = 128;\n"
         "\telse if (r_viewlighting.ambientlight < 0)\n"
         "\t\tcl.light_level = 0;\n"
         "\telse\n"
         "\t\tcl.light_level = r_viewlighting.ambientlight;"),
        ("engine/hexen2/r_main.c", "R_PrepareAlias drops #ifdef WEBSOFT guard",
         "#ifdef WEBSOFT\n"
         "\t\tSoft_ApplyModelOverbright (gl_overbright_models.integer,\n"
         "\t\t\t&lighting.ambientlight, &lighting.shadelight);\n"
         "#else\n"
         "\t\tSoft_ApplyModelOverbright (0,\n"
         "\t\t\t&lighting.ambientlight, &lighting.shadelight);\n"
         "#endif",
         "\t\tSoft_ApplyModelOverbright (gl_overbright_models.integer,\n"
         "\t\t\t&lighting.ambientlight, &lighting.shadelight);"),
        ("engine/hexen2/r_soft_web.c", "r_soft_web.c leaves gl_overbright_models in GPU-only block",
         '/* Read by r_main.c (R_PrepareAlias, R_DrawViewModel): model overbright (#12). */\n'
         'cvar_t\tgl_overbright_models = {"gl_overbright_models", "1", CVAR_ARCHIVE};\n',
         ""),
        ("engine/hexen2/menu.c", "menu.c hides GFX_OVERBRIGHT under WEBSOFT again",
         "\tcase GFX_MENUSCALE:\n\tcase GFX_COLORED_LM:",
         "\tcase GFX_MENUSCALE:\n\tcase GFX_OVERBRIGHT:\n\tcase GFX_COLORED_LM:"),
        ("engine/hexen2/menu.c", "menu.c drops GFX_OVERBRIGHT from soft-ok",
         "GFX_CONMAXCOLS, GFX_OVERBRIGHT, GFX_TORCH_DLIGHT,",
         "GFX_CONMAXCOLS, GFX_TORCH_DLIGHT,"),
    ]

    for rel, desc, old, new in mutants:
        if old not in files[rel]:
            raise AssertionError(f"wiring mutant anchor missing: {desc}")
        mutated = dict(files)
        mutated[rel] = files[rel].replace(old, new, 1)
        if not check_wiring(mutated):
            raise AssertionError(f"wiring mutant escaped gate: {desc}")
    return len(mutants)


def main() -> None:
    files = {
        "engine/h2shared/soft_alias_light.h": SOFT_LIGHT_H.read_text(),
        "engine/hexen2/r_main.c": R_MAIN_C.read_text(),
        "engine/hexen2/r_soft_web.c": R_SOFT_WEB.read_text(),
        "engine/hexen2/menu.c": MENU_C.read_text(),
    }

    errs = check_wiring(files)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        sys.exit(1)

    cc = find_cc()
    res = compile_and_run_c(cc, ROOT / "engine/h2shared", sanitizers=False)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + res.stderr)
        sys.exit("FAIL: soft_overbright_models_test (strict C99) failed")

    # Run under ASan + UBSan when the toolchain supports it.
    san = compile_and_run_c(cc, ROOT / "engine/h2shared", sanitizers=True)
    if san.returncode != 0:
        if "cannot find -lasan" in san.stderr or "libasan" in san.stderr:
            print("NOTE: libasan unavailable, skipped sanitizer pass")
        else:
            sys.stderr.write(san.stdout + san.stderr)
            sys.exit("FAIL: soft_overbright_models_test (ASan/UBSan) failed")
    else:
        print("PASS: soft_overbright_models_test (C99 + ASan/UBSan)")

    nc = run_c_logic_mutants(cc, files["engine/h2shared/soft_alias_light.h"])
    nw = run_wiring_mutants(files)
    print(f"PASS: test_soft_overbright_models ({nc}/{nc} C logic mutants, {nw}/{nw} wiring mutants caught)")


if __name__ == "__main__":
    main()
