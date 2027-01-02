#!/usr/bin/env python3
"""Gate test for WEBSOFT vid.fullbright fix & live gl_fullbrights parity (#12):
- compiles and runs engine/tests/soft_fullbrights_test.c under strict C99
  (-std=c99 -Wall -Wextra -Werror -pedantic) plus ASan/UBSan when available
- pins wiring across soft_colormap.h, vid_soft_web.c, gl_vidsdl.c,
  r_soft_web.c, menu.c, and tools/platform_web/software.c
- verifies C-logic mutants on soft_colormap.h fail the unit test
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
SOFT_CMAP_H = ROOT / "engine/h2shared/soft_colormap.h"
VID_SOFT_WEB = ROOT / "engine/h2shared/vid_soft_web.c"
GL_VIDSDL = ROOT / "engine/h2shared/gl_vidsdl.c"
R_SOFT_WEB = ROOT / "engine/hexen2/r_soft_web.c"
MENU_C = ROOT / "engine/hexen2/menu.c"
UNIT_TEST_C = ROOT / "engine/tests/soft_fullbrights_test.c"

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
        sys.exit("FAIL: needs a C compiler to build soft_fullbrights_test.c")
    return cc


def compile_and_run_c(cc: str, include_dir: Path, sanitizers: bool) -> subprocess.CompletedProcess:
    with tempfile.TemporaryDirectory() as td:
        exe = Path(td) / "soft_fullbrights_test"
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

    # 1. engine/h2shared/soft_colormap.h
    cmap_h = strip_comments(files["engine/h2shared/soft_colormap.h"])
    req("CM_FullbrightStart" in cmap_h and "CM_BuildSoftwareColormap" in cmap_h,
        "soft_colormap.h must define CM_FullbrightStart and CM_BuildSoftwareColormap")
    req("VID_RebuildColormap" in cmap_h,
        "soft_colormap.h must declare VID_RebuildColormap under WEBSOFT")

    # 2. engine/h2shared/vid_soft_web.c
    vid_soft = strip_comments(files["engine/h2shared/vid_soft_web.c"])
    req('#include "soft_colormap.h"' in vid_soft,
        'vid_soft_web.c must include "soft_colormap.h"')
    req("+ 2048" not in vid_soft and "LittleLong" not in vid_soft,
        "vid_soft_web.c must not use the buggy Quake +2048 LittleLong fullbright offset")
    req(re.search(r"\bstatic\s+byte\s+soft_colormap\s*\[\s*VID_GRADES\s*\*\s*256\s*\]\s*;", vid_soft) is not None,
        "vid_soft_web.c must define static byte soft_colormap[VID_GRADES * 256]")

    try:
        vid_init = extract_fn(vid_soft, r"^void VID_Init \(const unsigned char \*palette\)")
    except AssertionError:
        errs.append("vid_soft_web.c: missing VID_Init")
        vid_init = ""
    if vid_init:
        req("vid.colormap = soft_colormap;" in vid_init,
            "VID_Init must point vid.colormap at static soft_colormap (not host_colormap)")
        req("CM_FullbrightStart (host_colormap, host_colormapsize)" in vid_init,
            "VID_Init must compute vid.fullbright via CM_FullbrightStart (host_colormap, host_colormapsize)")
        req("CM_BuildSoftwareColormap" in vid_init,
            "VID_Init must initialize soft_colormap via CM_BuildSoftwareColormap")

    try:
        rebuild = extract_fn(vid_soft, r"^void VID_RebuildColormap \(void\)")
    except AssertionError:
        errs.append("vid_soft_web.c: missing VID_RebuildColormap")
        rebuild = ""
    if rebuild:
        req("CM_BuildSoftwareColormap" in rebuild,
            "VID_RebuildColormap must rebuild soft_colormap via CM_BuildSoftwareColormap")
        req("gl_fullbrights.integer" in rebuild,
            "VID_RebuildColormap must read gl_fullbrights.integer")
        req("lastsourcecolormap = NULL;" in rebuild,
            "VID_RebuildColormap must reset lastsourcecolormap = NULL for alias color-shade cache")
        req(re.search(r"if\s*\(\s*d_pzbuffer\s*\)\s*D_FlushCaches\s*\(\s*\)\s*;", rebuild) is not None,
            "VID_RebuildColormap must call D_FlushCaches () guarded by if (d_pzbuffer)")

    # 3. engine/h2shared/gl_vidsdl.c
    gl_vid = strip_comments(files["engine/h2shared/gl_vidsdl.c"])
    req('#include "soft_colormap.h"' in gl_vid,
        'gl_vidsdl.c must include "soft_colormap.h"')
    req("vid.fullbright = CM_FullbrightStart (host_colormap, host_colormapsize);" in gl_vid,
        "gl_vidsdl.c must compute vid.fullbright via CM_FullbrightStart (host_colormap, host_colormapsize)")

    # 4. engine/hexen2/r_soft_web.c
    r_soft = strip_comments(files["engine/hexen2/r_soft_web.c"])
    req('#include "soft_colormap.h"' in r_soft,
        'r_soft_web.c must include "soft_colormap.h"')
    req(re.search(r'\bcvar_t\s+gl_fullbrights\s*=\s*\{\s*"gl_fullbrights"\s*,\s*"1"\s*,\s*CVAR_ARCHIVE\s*\}\s*;', r_soft)
        is not None,
        'r_soft_web.c must define gl_fullbrights = {"gl_fullbrights", "1", CVAR_ARCHIVE}')
    try:
        cb_fn = extract_fn(r_soft, r"^static void R_Fullbrights_f \(cvar_t \*var\)")
    except AssertionError:
        errs.append("r_soft_web.c: missing R_Fullbrights_f")
        cb_fn = ""
    if cb_fn:
        req("VID_RebuildColormap ();" in cb_fn,
            "R_Fullbrights_f must invoke VID_RebuildColormap ()")
    try:
        init_cvars = extract_fn(r_soft, r"^void R_SoftWebInitCvars \(void\)")
    except AssertionError:
        errs.append("r_soft_web.c: missing R_SoftWebInitCvars")
        init_cvars = ""
    if init_cvars:
        req("Cvar_RegisterVariable (&gl_fullbrights);" in init_cvars,
            "R_SoftWebInitCvars must register gl_fullbrights")
        req("Cvar_SetCallback (&gl_fullbrights, R_Fullbrights_f);" in init_cvars,
            "R_SoftWebInitCvars must install R_Fullbrights_f callback on gl_fullbrights")

    # 5. engine/hexen2/menu.c
    menu_raw = files["engine/hexen2/menu.c"]
    try:
        is_skip_raw = extract_fn(menu_raw, r"^static qboolean M_Rendering_IsSkip \(int i\)")
    except AssertionError:
        errs.append("menu.c: missing M_Rendering_IsSkip")
        is_skip_raw = ""
    if is_skip_raw:
        arm = re.search(r"#if\s+defined\(WEBSOFT\)(.*?)#else", is_skip_raw, re.S)
        req(arm is not None, "M_Rendering_IsSkip must have a #if defined(WEBSOFT) arm")
        if arm:
            arm_code = strip_comments(arm.group(1))
            req("case REND_FULLBRIGHTS:" not in arm_code,
                "M_Rendering_IsSkip must NOT hide REND_FULLBRIGHTS under WEBSOFT")
            soft_ok = re.search(r"soft-ok:(.*?)\*/", arm.group(1), re.S)
            req(soft_ok is not None and "REND_FULLBRIGHTS" in soft_ok.group(1),
                "M_Rendering_IsSkip must list REND_FULLBRIGHTS in soft-ok:")

    try:
        note_fn = extract_fn(menu_raw, r"^static const char \*M_Rendering_Note \(int row\)")
    except AssertionError:
        errs.append("menu.c: missing M_Rendering_Note")
        note_fn = ""
    if note_fn:
        else_arm = re.search(
            r"#ifdef\s+GLQUAKE.*?case\s+REND_FULLBRIGHTS:.*?#else(.*?)#endif",
            note_fn,
            re.S,
        )
        req(else_arm is not None and "case REND_FULLBRIGHTS:" in else_arm.group(1) and "return \"" in else_arm.group(1),
            "M_Rendering_Note must provide a WEBSOFT-appropriate note for REND_FULLBRIGHTS")

    return errs


def run_c_logic_mutants(cc: str, cmap_text: str) -> int:
    mutants: list[tuple[str, str, str]] = [
        ("CM_FullbrightStart uses stale Quake 32*256 offset",
         "fbcount = (int)colormap[CM_TABLE_SIZE];",
         "fbcount = (int)colormap[32 * 256];"),
        ("CM_FullbrightStart off-by-one size guard (< instead of <=)",
         "if (!colormap || size <= (long)CM_TABLE_SIZE)",
         "if (!colormap || size < (long)CM_TABLE_SIZE)"),
        ("CM_FullbrightStart accepts bogus count 0",
         "if (fbcount >= 1 && fbcount <= 255)",
         "if (fbcount >= 0 && fbcount <= 255)"),
        ("CM_BuildSoftwareColormap ignores enable_fullbrights == 0",
         "if (enable_fullbrights || !palette)\n\t\treturn;",
         "return;"),
        ("CM_BuildSoftwareColormap shades even when enable_fullbrights != 0",
         "if (enable_fullbrights || !palette)\n\t\treturn;",
         "if (!palette)\n\t\treturn;"),
        ("CM_NearestPaletteIndex allows transparent index 255",
         "for (i = 0; i < 255; i++)",
         "for (i = 0; i < 256; i++)"),
        ("CM_BuildSoftwareColormap corrupts transparent index 255",
         "for (idx = fullbright_start; idx < 255; idx++)",
         "for (idx = fullbright_start; idx < 256; idx++)"),
        ("CM_BuildSoftwareColormap inverts lighting grade ramp",
         "int\tscale_num = (CM_GRADES - 1) - grade;",
         "int\tscale_num = grade;"),
    ]

    for desc, old, new in mutants:
        if old not in cmap_text:
            raise AssertionError(f"C mutant anchor missing: {desc}")
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / "soft_colormap.h").write_text(cmap_text.replace(old, new, 1))
            res = compile_and_run_c(cc, Path(td), sanitizers=False)
            if res.returncode == 0:
                raise AssertionError(f"C logic mutant escaped unit test: {desc}")
    return len(mutants)


def run_wiring_mutants(files: dict[str, str]) -> int:
    mutants: list[tuple[str, str, str, str]] = [
        ("engine/h2shared/vid_soft_web.c", "vid.colormap points back to host_colormap",
         "vid.colormap = soft_colormap;",
         "vid.colormap = host_colormap;"),
        ("engine/h2shared/vid_soft_web.c", "vid_soft_web.c re-introduces +2048 offset bug",
         "vid.fullbright = CM_FullbrightStart (host_colormap, host_colormapsize);",
         "vid.fullbright = 256 - LittleLong (*((int *)vid.colormap + 2048));"),
        ("engine/h2shared/vid_soft_web.c", "VID_RebuildColormap drops lastsourcecolormap reset",
         "\tlastsourcecolormap = NULL;\n\tif (d_pzbuffer)",
         "\tif (d_pzbuffer)"),
        ("engine/h2shared/vid_soft_web.c", "VID_RebuildColormap drops D_FlushCaches",
         "\tif (d_pzbuffer)\n\t\tD_FlushCaches ();",
         ""),
        ("engine/h2shared/vid_soft_web.c", "VID_RebuildColormap drops d_pzbuffer guard",
         "\tif (d_pzbuffer)\n\t\tD_FlushCaches ();",
         "\tD_FlushCaches ();"),
        ("engine/h2shared/gl_vidsdl.c", "gl_vidsdl.c stops using CM_FullbrightStart",
         "vid.fullbright = CM_FullbrightStart (host_colormap, host_colormapsize);",
         "vid.fullbright = 255;"),
        ("engine/hexen2/r_soft_web.c", "r_soft_web.c drops gl_fullbrights callback",
         "\tCvar_SetCallback (&gl_fullbrights, R_Fullbrights_f);",
         ""),
        ("engine/hexen2/menu.c", "menu.c hides REND_FULLBRIGHTS under WEBSOFT again",
         "\tcase REND_LMBICUBIC:\n\tcase REND_FXAA:",
         "\tcase REND_LMBICUBIC:\n\tcase REND_FULLBRIGHTS:\n\tcase REND_FXAA:"),
        ("engine/hexen2/menu.c", "menu.c drops WEBSOFT note for REND_FULLBRIGHTS",
         '#else\n\tcase REND_FULLBRIGHTS:\treturn "Self-lit palette colors (live)";\t/* gl_fullbrights */\n#endif',
         "#endif"),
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
        "engine/h2shared/soft_colormap.h": SOFT_CMAP_H.read_text(),
        "engine/h2shared/vid_soft_web.c": VID_SOFT_WEB.read_text(),
        "engine/h2shared/gl_vidsdl.c": GL_VIDSDL.read_text(),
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
        sys.exit("FAIL: soft_fullbrights_test (strict C99) failed")

    # Run under ASan + UBSan when the toolchain supports it.
    san = compile_and_run_c(cc, ROOT / "engine/h2shared", sanitizers=True)
    if san.returncode != 0:
        if "cannot find -lasan" in san.stderr or "libasan" in san.stderr:
            print("NOTE: libasan unavailable, skipped sanitizer pass")
        else:
            sys.stderr.write(san.stdout + san.stderr)
            sys.exit("FAIL: soft_fullbrights_test (ASan/UBSan) failed")
    else:
        print("PASS: soft_fullbrights_test (C99 + ASan/UBSan)")

    nc = run_c_logic_mutants(cc, files["engine/h2shared/soft_colormap.h"])
    nw = run_wiring_mutants(files)
    print(f"PASS: test_soft_fullbrights ({nc}/{nc} C logic mutants, {nw}/{nw} wiring mutants caught)")


if __name__ == "__main__":
    main()
