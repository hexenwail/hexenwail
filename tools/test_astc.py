#!/usr/bin/env python3
"""Gate test for ASTC compressed texture support (#1304 T1):
- compiles and runs engine/tests/astc_test.c against engine/h2shared/gl_astc.h
- verifies gl_have_astc declaration, GL/GLES/WebGL extension probe, -gpu reset,
  img_dds.c ASTC whitelist/alpha/support/variable-block mip sizing, and imgcheck
- verifies mutations fail the gate
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GLQUAKE_H = ROOT / "engine/h2shared/glquake.h"
GL_VIDSDL = ROOT / "engine/h2shared/gl_vidsdl.c"
IMG_DDS = ROOT / "engine/h2shared/img_dds.c"
IMGCHECK = ROOT / "engine/tests/img_load/imgcheck.c"
TEST_C = ROOT / "engine/tests/astc_test.c"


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


def check_wiring(glquake: str, vidsdl: str, dds: str, imgcheck: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    req("extern\tqboolean\tgl_have_astc;" in glquake,
        "glquake.h must declare extern qboolean gl_have_astc")
    req('#include "gl_astc.h"' in glquake,
        "glquake.h must include gl_astc.h")

    req("qboolean\tgl_have_astc = false;" in vidsdl,
        "gl_vidsdl.c must define gl_have_astc = false")
    req("gl_have_astc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)" in vidsdl,
        "gl_vidsdl.c -gpu init must probe gl_have_astc via RG_SupportsCompressed")

    gl_init = extract_fn(vidsdl, "static void GL_Init (void)")
    req('SDL_GL_ExtensionSupported("GL_KHR_texture_compression_astc_ldr")' in gl_init,
        "GL_Init must probe GL_KHR_texture_compression_astc_ldr")
    req('SDL_GL_ExtensionSupported("GL_OES_texture_compression_astc")' in gl_init,
        "GL_Init must probe GL_OES_texture_compression_astc")
    req('SDL_GL_ExtensionSupported("WEBGL_compressed_texture_astc")' in gl_init,
        "GL_Init must probe WEBGL_compressed_texture_astc")
    req("if (gl_have_astc)" in gl_init and '"ASTC"' in gl_init,
        "GL_Init must log ASTC in Texture compression diagnostics")

    blk = extract_fn(dds, "static int IMG_BlockBytes (unsigned int glformat)")
    req("ASTC_IsFormat (glformat)" in blk and "return ASTC_BLOCK_BYTES;" in blk,
        "IMG_BlockBytes must whitelist ASTC formats at ASTC_BLOCK_BYTES")

    alpha = extract_fn(dds, "static qboolean IMG_FormatHasAlpha (unsigned int glformat)")
    req("ASTC_IsFormat (glformat)" in alpha and "return true;" in alpha,
        "IMG_FormatHasAlpha must mark ASTC formats as having alpha")

    supp = extract_fn(dds, "static qboolean IMG_FormatSupported (unsigned int glformat)")
    req("ASTC_IsFormat (glformat)" in supp and "return gl_have_astc;" in supp,
        "IMG_FormatSupported must gate ASTC on gl_have_astc")

    mip = extract_fn(dds, "static size_t IMG_MipBytes (unsigned int glformat, int w, int h, int blockbytes)")
    req("ASTC_BlockDims (glformat, &bw, &bh);" in mip,
        "IMG_MipBytes must resolve variable ASTC block dimensions")
    req("(w + bw - 1) / bw" in mip and "(h + bh - 1) / bh" in mip,
        "IMG_MipBytes must compute ceil(w/bw) and ceil(h/bh)")

    ktx = extract_fn(dds, "qboolean IMG_LoadKTX (const char *filename, imgreplace_t *out)")
    req("IMG_MipBytes (glinternal, w, h, blockbytes)" in ktx,
        "IMG_LoadKTX must pass glinternal to IMG_MipBytes")

    chain = extract_fn(dds, "static qboolean IMG_BuildMipChain (imgreplace_t *out, fshandle_t *file, size_t remaining,\n\t\t\t\t   int nummips, int blockbytes)")
    req("IMG_MipBytes (out->glformat, w, h, blockbytes)" in chain,
        "IMG_BuildMipChain must pass out->glformat to IMG_MipBytes")

    req("gl_have_astc" in imgcheck and "Case_KTX_ASTC" in imgcheck,
        "imgcheck.c must define gl_have_astc and run Case_KTX_ASTC")

    return errs


def run_unit_test() -> None:
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="astc_test.") as td:
        exe = Path(td) / "astc_test"
        subprocess.run(
            [cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'engine/h2shared'}",
             str(TEST_C), "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def run_mutants(glquake: str, vidsdl: str, dds: str, imgcheck: str) -> None:
    mutants = [
        ("drop gl_have_astc extern", "glquake",
         lambda s: s.replace("extern\tqboolean\tgl_have_astc;", "")),
        ("drop gl_astc.h include", "glquake",
         lambda s: s.replace('#include "gl_astc.h"', "")),
        ("drop gl_have_astc -gpu probe", "vidsdl",
         lambda s: s.replace("gl_have_astc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)",
                             "gl_have_astc = false && RG_SupportsCompressed (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)")),
        ("drop KHR ASTC extension probe", "vidsdl",
         lambda s: s.replace('SDL_GL_ExtensionSupported("GL_KHR_texture_compression_astc_ldr")', "false")),
        ("drop OES ASTC extension probe", "vidsdl",
         lambda s: s.replace('SDL_GL_ExtensionSupported("GL_OES_texture_compression_astc")', "false")),
        ("drop WebGL ASTC extension probe", "vidsdl",
         lambda s: s.replace('SDL_GL_ExtensionSupported("WEBGL_compressed_texture_astc")', "false")),
        ("drop ASTC diagnostic log", "vidsdl",
         lambda s: s.replace("if (gl_have_astc)", "if (0)")),
        ("drop IMG_BlockBytes ASTC check", "dds",
         lambda s: s.replace("return ASTC_BLOCK_BYTES;", "return 0;")),
        ("drop IMG_FormatHasAlpha ASTC check", "dds",
         lambda s: s.replace("if (ASTC_IsFormat (glformat))\n\t\treturn true;", "")),
        ("drop IMG_FormatSupported ASTC gate", "dds",
         lambda s: s.replace("return gl_have_astc;", "return false;")),
        ("hardcode 4x4 in IMG_MipBytes", "dds",
         lambda s: s.replace("ASTC_BlockDims (glformat, &bw, &bh);", "")),
        ("drop Case_KTX_ASTC from imgcheck", "imgcheck",
         lambda s: s.replace("Case_KTX_ASTC", "Case_Removed")),
    ]
    for name, which, fn in mutants:
        args = {"glquake": glquake, "vidsdl": vidsdl, "dds": dds, "imgcheck": imgcheck}
        mutated = fn(args[which])
        assert mutated != args[which], f"mutant {name!r} was a no-op"
        args[which] = mutated
        errs = check_wiring(args["glquake"], args["vidsdl"], args["dds"], args["imgcheck"])
        if not errs:
            raise AssertionError(f"mutant {name!r} escaped check_wiring")
    print(f"test_astc: all {len(mutants)} wiring mutants caught")


def main() -> int:
    run_unit_test()
    glquake = GLQUAKE_H.read_text(encoding="utf-8")
    vidsdl = GL_VIDSDL.read_text(encoding="utf-8")
    dds = IMG_DDS.read_text(encoding="utf-8")
    imgcheck = IMGCHECK.read_text(encoding="utf-8")
    errs = check_wiring(glquake, vidsdl, dds, imgcheck)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1
    run_mutants(glquake, vidsdl, dds, imgcheck)
    print("test_astc: wiring and unit checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
