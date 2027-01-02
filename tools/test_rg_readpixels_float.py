#!/usr/bin/env python3
"""Gate test for SDL_GPU float framebuffer readback & auto-exposure status (#77):
- compiles and runs engine/tests/rg_readpixels_float_test.c against
  engine/h2shared/rg_half_float.h under ASan+UBSan (when supported) covering
  all 65,536 IEEE-754 binary16 patterns (+-0, normals, subnormals, +-Inf, NaN)
  and RGBA16F -> RGBA32F unpack
- verifies rg_half_float.h USE_SDL_GPU guard, rg_target.c RG_ReadPixels
  float32 / float16 / overflow / bounds / mismatch wiring, rg_device.h docs,
  and gl_postprocess.c PP_AutoExposureStatus_f (no -gpu early bailout,
  checked R_ReadPixels return value, read FBO restored before error return)
- verifies runtime binary16/unpack mutants and wiring mutants all fail
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HALF_H = ROOT / "engine/h2shared/rg_half_float.h"
RG_TARGET = ROOT / "engine/h2shared/rg_target.c"
RG_DEVICE = ROOT / "engine/h2shared/rg_device.h"
GL_PP = ROOT / "engine/h2shared/gl_postprocess.c"
TEST_C = ROOT / "engine/tests/rg_readpixels_float_test.c"

COMMENT_RE = re.compile(r"//.*?$|/\*.*?\*/", re.MULTILINE | re.DOTALL)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub(
        lambda m: "".join("\n" if ch == "\n" else " " for ch in m.group(0)), text
    )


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


def check_wiring(half_h: str, rg_tgt: str, rg_dev: str, gl_pp: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    # 1. rg_half_float.h USE_SDL_GPU guard and helpers
    half_code = strip_comments(half_h)
    req(
        re.search(r"#\s*ifndef\s+USE_SDL_GPU\s*\n\s*#\s*error\b", half_code) is not None,
        "rg_half_float.h must carry `#ifndef USE_SDL_GPU / #error` guard",
    )
    req(
        "static inline float RG_HalfToFloat (uint16_t h)" in half_code,
        "rg_half_float.h must define RG_HalfToFloat",
    )
    req(
        "static inline void RG_UnpackRGBA16FToFloat (const void *src, float *dst, size_t npixels)"
        in half_code,
        "rg_half_float.h must define RG_UnpackRGBA16FToFloat",
    )

    # 2. rg_target.c RG_ReadPixels float support, guards, and invariants
    tgt_code = strip_comments(rg_tgt)
    req('#include "rg_half_float.h"' in tgt_code, "rg_target.c must include rg_half_float.h")
    try:
        rp = extract_fn(
            tgt_code,
            "qboolean RG_ReadPixels (GLint x, GLint y, GLsizei width, GLsizei height,\n"
            "\t\t\tGLenum format, GLenum type, void *pixels)",
        )
    except AssertionError:
        errs.append("rg_target.c: missing RG_ReadPixels")
        rp = ""
    if rp:
        req(
            "RGTG_Resolve (rgfb_read, false, &src)" in rp,
            "RG_ReadPixels must resolve rgfb_read read-side via RGTG_Resolve",
        )
        req(
            "type != GL_UNSIGNED_BYTE && type != GL_FLOAT" in rp,
            "RG_ReadPixels must accept GL_UNSIGNED_BYTE and GL_FLOAT only",
        )
        req(
            "SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM" in rp,
            "RG_ReadPixels must support R8G8B8A8_UNORM",
        )
        req(
            "SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT" in rp and "bpp = 16;" in rp,
            "RG_ReadPixels must support R32G32B32A32_FLOAT (16 B/px)",
        )
        req(
            "SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT" in rp
            and "bpp = 8;" in rp
            and "unpack_half = true;" in rp,
            "RG_ReadPixels must support R16G16B16A16_FLOAT (8 B/px + unpack)",
        )
        req(
            "RG_UnpackRGBA16FToFloat (scratch, (float *) pixels, (size_t) npixels);" in rp,
            "RG_ReadPixels must unpack RGBA16F via RG_UnpackRGBA16FToFloat",
        )
        req(
            "0xFFFFFFFFu / out_bpp" in rp,
            "RG_ReadPixels must guard against 32-bit byte-count overflow",
        )
        req(
            "RG_Frame_Readback (&r, NULL, scratch, bytes)" in rp
            and "RG_Frame_Readback (&r, NULL, pixels, bytes)" in rp,
            "RG_ReadPixels must download through RG_Frame_Readback",
        )
        req(
            "if (!pixels)" in rp or "else if (!pixels)" in rp,
            "RG_ReadPixels must reject NULL pixel buffer",
        )

    # 3. rg_device.h declaration and updated comment
    req(
        "qboolean RG_ReadPixels (GLint x, GLint y, GLsizei width, GLsizei height,\n"
        "\t\t\tGLenum format, GLenum type, void *pixels);" in rg_dev,
        "rg_device.h must declare RG_ReadPixels",
    )
    req(
        "RGBA32F" in rg_dev and "RGBA16F" in rg_dev,
        "rg_device.h RG_ReadPixels doc comment must document RGBA32F and RGBA16F",
    )

    # 4. gl_postprocess.c PP_AutoExposureStatus_f removes -gpu bailout and checks R_ReadPixels
    pp_code = strip_comments(gl_pp)
    try:
        st = extract_fn(pp_code, "static void PP_AutoExposureStatus_f (void)")
    except AssertionError:
        errs.append("gl_postprocess.c: missing PP_AutoExposureStatus_f")
        st = ""
    if st:
        req(
            "R_GPU" not in st and "USE_SDL_GPU" not in st,
            "PP_AutoExposureStatus_f must not bail out under -gpu / R_GPU ()",
        )
        req(
            "reads back RGBA8 only" not in gl_pp,
            "gl_postprocess.c must remove stale '-gpu reads back RGBA8 only' bailout",
        )
        i_bind = st.find("R_BindFramebuffer (GL_READ_FRAMEBUFFER, ae_exp_fbo[ae_cur]);")
        i_read = st.find("ok = R_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, v);")
        i_rest = st.find("R_BindFramebuffer (GL_READ_FRAMEBUFFER, prev);")
        i_chk = st.find("if (!ok)")
        req(
            0 <= i_bind < i_read < i_rest < i_chk,
            "PP_AutoExposureStatus_f must bind ae_exp_fbo, check R_ReadPixels return value, "
            "restore prev READ framebuffer, then handle !ok",
        )

    return errs


def detect_sanitizers(cc: str, td: Path) -> list[str]:
    probe = td / "san_probe.c"
    exe = td / "san_probe"
    probe.write_text("int main(void) { return 0; }\n", encoding="utf-8")
    r = subprocess.run(
        [cc, "-std=c99", "-fsanitize=address,undefined", str(probe), "-o", str(exe)],
        capture_output=True,
        text=True,
    )
    if r.returncode == 0:
        r2 = subprocess.run([str(exe)], capture_output=True, text=True)
        if r2.returncode == 0:
            return ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    return []


def run_unit_test(cc: str, half_src: str, san_flags: list[str]) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="rg_readpx_f.") as td:
        t = Path(td)
        (t / "rg_half_float.h").write_text(half_src, encoding="utf-8")
        exe = t / "rg_readpixels_float_test"
        cmd = (
            [cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror", "-DUSE_SDL_GPU"]
            + san_flags
            + [f"-I{t}", str(TEST_C), "-lm", "-o", str(exe)]
        )
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            return False, f"compile failed:\n{r.stderr}"
        r2 = subprocess.run([str(exe)], capture_output=True, text=True)
        if r2.returncode != 0:
            return False, (r2.stdout + r2.stderr)
        return True, r2.stdout.strip()


def run_mutants(
    cc: str, san_flags: list[str], half_h: str, rg_tgt: str, rg_dev: str, gl_pp: str
) -> None:
    # A. Runtime C mutants on rg_half_float.h (must fail rg_readpixels_float_test.c)
    c_mutants = [
        ("drop sign bit", "uint32_t\tsign = ((uint32_t)(h & 0x8000u)) << 16;", "uint32_t\tsign = 0u;"),
        ("wrong normal exponent bias", "(exp + 112u) << 23", "(exp + 113u) << 23"),
        ("wrong subnormal start exp", "uint32_t\te = 113u;", "uint32_t\te = 112u;"),
        ("drop subnormal loop", "while ((mant & 0x0400u) == 0u)", "if (0)"),
        ("Inf becomes NaN", "bits = sign | 0x7F800000u;", "bits = sign | 0x7FC00000u;"),
        ("NaN loses quiet bit", "bits = sign | 0x7FC00000u | (mant << 13);", "bits = sign | 0x7F800000u;"),
        ("swap unpack G/B lanes",
         "out[1] = RG_HalfToFloat (h[1]);\n\t\tout[2] = RG_HalfToFloat (h[2]);",
         "out[1] = RG_HalfToFloat (h[2]);\n\t\tout[2] = RG_HalfToFloat (h[1]);"),
        ("wrong unpack input stride", "i++, in += 8, out += 4", "i++, in += 4, out += 4"),
    ]
    for name, old, new in c_mutants:
        mut = half_h.replace(old, new, 1)
        assert mut != half_h, f"C mutant {name!r} was a no-op"
        ok, _ = run_unit_test(cc, mut, san_flags)
        if ok:
            raise AssertionError(f"C mutant {name!r} escaped rg_readpixels_float_test.c")

    # B. Source wiring mutants (must fail check_wiring)
    wiring_mutants = [
        ("drop USE_SDL_GPU guard in rg_half_float.h", "half",
         lambda s: s.replace("#ifndef USE_SDL_GPU\n#error rg_half_float.h belongs to the SDL_GPU backend; include it only under USE_SDL_GPU\n#endif", "")),
        ("drop GL_FLOAT acceptance in RG_ReadPixels", "tgt",
         lambda s: s.replace("type != GL_UNSIGNED_BYTE && type != GL_FLOAT", "type != GL_UNSIGNED_BYTE")),
        ("drop RGBA32F arm in RG_ReadPixels", "tgt",
         lambda s: s.replace("SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT", "SDL_GPU_TEXTUREFORMAT_INVALID")),
        ("drop RGBA16F unpack in RG_ReadPixels", "tgt",
         lambda s: s.replace("RG_UnpackRGBA16FToFloat (scratch, (float *) pixels, (size_t) npixels);", "")),
        ("drop overflow guard in RG_ReadPixels", "tgt",
         lambda s: s.replace("if (w > 0xFFFFFFFFu / out_bpp || h > (0xFFFFFFFFu / out_bpp) / w)", "if (0)")),
        ("drop NULL pixels guard in RG_ReadPixels", "tgt",
         lambda s: s.replace("else if (!pixels)\n\t\twhy = \"glReadPixels into a NULL pixel buffer (nothing read)\";\n", "")),
        ("reintroduce -gpu bailout in PP_AutoExposureStatus_f", "pp",
         lambda s: s.replace(
             "prev = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);",
             "if (R_GPU ()) return;\n\tprev = R_FramebufferBinding (GL_READ_FRAMEBUFFER_BINDING);",
         )),
        ("drop R_ReadPixels return check in PP_AutoExposureStatus_f", "pp",
         lambda s: s.replace(
             "ok = R_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, v);",
             "R_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, v); ok = true;",
         )),
    ]
    for name, which, fn in wiring_mutants:
        h, t, d, p = half_h, rg_tgt, rg_dev, gl_pp
        if which == "half":
            h = fn(h)
            assert h != half_h, f"wiring mutant {name!r} was a no-op"
        elif which == "tgt":
            t = fn(t)
            assert t != rg_tgt, f"wiring mutant {name!r} was a no-op"
        elif which == "dev":
            d = fn(d)
            assert d != rg_dev, f"wiring mutant {name!r} was a no-op"
        else:
            p = fn(p)
            assert p != gl_pp, f"wiring mutant {name!r} was a no-op"
        errs = check_wiring(h, t, d, p)
        if not errs:
            raise AssertionError(f"wiring mutant {name!r} escaped check_wiring")

    print(
        f"test_rg_readpixels_float: all {len(c_mutants)} C mutants and "
        f"{len(wiring_mutants)} wiring mutants caught"
    )


def main() -> int:
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")

    half_h = HALF_H.read_text(encoding="utf-8")
    rg_tgt = RG_TARGET.read_text(encoding="utf-8")
    rg_dev = RG_DEVICE.read_text(encoding="utf-8")
    gl_pp = GL_PP.read_text(encoding="utf-8")

    with tempfile.TemporaryDirectory(prefix="rg_readpx_san.") as td:
        san_flags = detect_sanitizers(cc, Path(td))

    ok, msg = run_unit_test(cc, half_h, san_flags)
    if not ok:
        print(f"FAIL: rg_readpixels_float_test.c:\n{msg}", file=sys.stderr)
        return 1
    print(msg + (" [ASan+UBSan]" if san_flags else ""))

    errs = check_wiring(half_h, rg_tgt, rg_dev, gl_pp)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1

    if "--no-mutants" not in sys.argv:
        run_mutants(cc, san_flags, half_h, rg_tgt, rg_dev, gl_pp)

    print("test_rg_readpixels_float: unit, wiring, and mutation checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
