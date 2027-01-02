#!/usr/bin/env python3
"""Gate test + mutants for SDL_GPU SSR depth-sampling guard and fullscreen
viewport routing (#77):
- verifies PP_SsrPass in engine/h2shared/gl_postprocess.c guards depth sampling
  with `#ifdef USE_SDL_GPU / if (R_GPU () && !RG_DepthSampled ()) return false; / #endif`
  ahead of R_BindTextureSlot (1, depth) (matching PP_DofPass / GL_SoftDepth_Capture)
- verifies GL_PostProcess_GPUStatus and PP_CreateFBO's -gpu MSAA warning list
  DOF, SSR, and sunshafts alongside Hi-Z, soft particles, and SSAO
- verifies VID_SwitchWindow in engine/h2shared/gl_vidsdl.c routes its viewport
  through R_SetViewport instead of bare glViewport_fp, and that no desktop
  non-self-test function in gl_vidsdl.c calls bare glViewport_fp
- compiles and runs the real PP_SsrPass under -DUSE_SDL_GPU (with ASan+UBSan
  when available) to confirm zero texture binds / draws when !RG_DepthSampled ()
  or MSAA under -gpu, full execution when sampleable under -gpu, and unchanged
  GL behavior when !R_GPU ()
- verifies both wiring and behavioral mutants fail the gate
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GL_PP = ROOT / "engine/h2shared/gl_postprocess.c"
GL_VIDSDL = ROOT / "engine/h2shared/gl_vidsdl.c"

COMMENT_RE = re.compile(r"//.*?$|/\*.*?\*/", re.MULTILINE | re.DOTALL)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub(
        lambda m: "".join("\n" if ch == "\n" else " " for ch in m.group(0)), text
    )


def squash(text: str) -> str:
    return re.sub(r"\s+", "", text)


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


def find_all_functions(code: str) -> list[tuple[str | None, int, int]]:
    out: list[tuple[str | None, int, int]] = []
    depth, i, n = 0, 0, len(code)
    start = None
    while i < n:
        c = code[i]
        if c in ('"', "'"):
            j = i + 1
            while j < n and code[j] != c and code[j] != "\n":
                j += 2 if code[j] == "\\" else 1
            i = j + 1
            continue
        if c == "{":
            if depth == 0:
                head = code[max(0, i - 400):i]
                head = re.sub(r"^[ \t]*#.*$", "", head, flags=re.M)
                m = re.search(r"(\w+)\s*\([^;{}]*\)\s*$", head)
                start = (m.group(1) if m else None, i)
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0 and start:
                out.append((start[0], start[1], i))
                start = None
        i += 1
    return out


def check_wiring(pp_raw: str, vid_raw: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    pp = strip_comments(pp_raw)
    vid = strip_comments(vid_raw)

    # 1. PP_SsrPass: RG_DepthSampled () and MSAA guards under USE_SDL_GPU
    try:
        ssr_pass = extract_fn(pp, "static qboolean PP_SsrPass (GLuint src_color_tex)")
    except AssertionError:
        errs.append("gl_postprocess.c: missing PP_SsrPass")
        ssr_pass = ""

    if ssr_pass:
        m_msaa = re.search(
            r"if\s*\(\s*pp_samples\s*>\s*1\s*\)\s*\{\s*"
            r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*"
            r"return\s+false\s*;\s*#\s*endif",
            ssr_pass,
        )
        req(
            m_msaa is not None,
            "gl_postprocess.c: PP_SsrPass must return false under -gpu MSAA (pp_samples > 1)",
        )
        m_guard = re.search(
            r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*&&\s*!\s*RG_DepthSampled\s*\(\s*\)\s*\)\s*"
            r"return\s+false\s*;\s*#\s*endif",
            ssr_pass,
        )
        m_bind = re.search(r"\bR_BindTextureSlot\s*\(\s*1\s*,\s*depth\s*\)", ssr_pass)
        m_draw = re.search(r"\bR_DrawArrays\s*\(", ssr_pass)
        req(
            m_guard is not None,
            "gl_postprocess.c: PP_SsrPass must guard depth sampling with "
            "`#ifdef USE_SDL_GPU / if (R_GPU () && !RG_DepthSampled ()) return false; / #endif`",
        )
        if m_guard and m_bind:
            req(
                m_guard.end() <= m_bind.start(),
                "gl_postprocess.c: PP_SsrPass RG_DepthSampled () guard must precede R_BindTextureSlot (1, depth)",
            )
        if m_guard and m_draw:
            req(
                m_guard.end() <= m_draw.start(),
                "gl_postprocess.c: PP_SsrPass RG_DepthSampled () guard must precede R_DrawArrays",
            )

    # 2. GL_PostProcess_GPUStatus & PP_CreateFBO MSAA warning
    try:
        gpu_status = extract_fn(pp, "void GL_PostProcess_GPUStatus (void)")
    except AssertionError:
        errs.append("gl_postprocess.c: missing GL_PostProcess_GPUStatus")
        gpu_status = ""

    if gpu_status:
        for eff in ("Hi-Z", "soft particles", "SSAO", "DOF", "SSR", "sunshafts"):
            req(
                eff in gpu_status,
                f"gl_postprocess.c: GL_PostProcess_GPUStatus must list {eff} among MSAA-disabled effects",
            )

    try:
        create_fbo = extract_fn(pp, "static qboolean PP_CreateFBO (int width, int height)")
    except AssertionError:
        errs.append("gl_postprocess.c: missing PP_CreateFBO")
        create_fbo = ""

    if create_fbo:
        m_warn = re.search(r'WARNING: %dx MSAA on SDL_GPU disables depth sampling\..*?;', create_fbo, re.S)
        req(m_warn is not None, "gl_postprocess.c: missing -gpu MSAA depth-sampling warning in PP_CreateFBO")
        if m_warn:
            for eff in ("Hi-Z", "soft particles", "SSAO", "DOF", "SSR", "sunshafts"):
                req(
                    eff in m_warn.group(0),
                    f"gl_postprocess.c: PP_CreateFBO MSAA warning must list {eff}",
                )

    # 3. VID_SwitchWindow routes fullscreen viewport through R_SetViewport
    try:
        sw = extract_fn(vid, "static void VID_SwitchWindow (int dir)")
    except AssertionError:
        errs.append("gl_vidsdl.c: missing VID_SwitchWindow")
        sw = ""

    if sw:
        req(
            "glViewport_fp" not in sw,
            "gl_vidsdl.c: VID_SwitchWindow must not call bare glViewport_fp",
        )
        req(
            "R_SetViewport(0,0,video.drawable.width,video.drawable.height);" in squash(sw),
            "gl_vidsdl.c: VID_SwitchWindow must call R_SetViewport (0, 0, video.drawable.width, video.drawable.height)",
        )

    # 4. No other desktop non-self-test bare glViewport_fp in gl_vidsdl.c
    funcs = find_all_functions(vid)
    allowed_vp = {"GL_RunFramebufferSelfTest", "Hexenwail_ResizeCanvas"}
    for m in re.finditer(r"\bglViewport_fp\s*\(", vid):
        fn = next((f[0] for f in funcs if f[1] < m.start() < f[2]), None)
        if fn not in allowed_vp:
            ln = vid.count("\n", 0, m.start()) + 1
            errs.append(f"gl_vidsdl.c:{ln}: {fn} calls bare glViewport_fp instead of R_SetViewport")

    return errs


SSR_HARNESS_HEAD = r'''
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gl_dof_math.h"
#include "gl_ssr_math.h"

typedef int qboolean;
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
#define true 1
#define false 0

#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_FRAMEBUFFER 0x8D40
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_NEAREST 0x2600
#define GL_TRIANGLES 0x0004

typedef struct { float value; int integer; } cvar_t;
typedef struct { int x, y, width, height; } vrect_t;
typedef struct { vrect_t vrect; } refdef_t;
typedef struct { int width, height; } viddef_t;
typedef struct { float p0[4], p1[4], p2[4], p3[4], p4[4]; } ssr_params_t;

static cvar_t gl_farclip = { 16384.0f, 16384 };
static cvar_t r_ssr_strength = { 0.5f, 0 };
static cvar_t r_ssr_maxsteps = { 32.0f, 32 };
static cvar_t r_ssr_maxdist = { 512.0f, 512 };
static cvar_t r_ssr_thickness = { 16.0f, 16 };
static cvar_t r_ssr_slope = { 0.7f, 0 };

static refdef_t r_refdef = { { 0, 0, 640, 480 } };
static viddef_t vid = { 640, 480 };
static qboolean gl_clipcontrol_able = true;
static float gldepthmin = 0.0f, gldepthmax = 1.0f;

static qboolean ssr_view_valid;
static GLuint ssr_fbo = 10, ssr_depth_fbo = 11, ssr_depth_tex = 12;
static GLuint pp_fbo = 20, pp_depth_tex = 21;
static GLuint ssr_vao = 30, ssr_prog = 31;
static int pp_width = 640, pp_height = 480, pp_samples = 1;
static float ssr_world_mv[16] = {
	1, 0, 0, 0,
	0, 1, 0, 0,
	0, 0, 1, 0,
	0, 0, 0, 1
};
static float ssr_p00 = 1.0f, ssr_p11 = 1.0f;
static ssr_params_t ssr_params;

static qboolean fake_gpu = true;
static qboolean fake_depth_sampled = true;
static int blit_calls, bind_slot_calls, depth_slot_binds, draw_calls, push_calls;
static GLuint bound_slot[4];

static qboolean R_GPU (void) { return fake_gpu; }
static qboolean RG_DepthSampled (void) { return fake_depth_sampled; }

static void R_BindFramebuffer (GLenum target, GLuint fbo) { (void)target; (void)fbo; }
static qboolean R_BlitFramebuffer (int sx0, int sy0, int sx1, int sy1,
				   int dx0, int dy0, int dx1, int dy1,
				   GLenum mask, GLenum filter)
{
	(void)sx0; (void)sy0; (void)sx1; (void)sy1;
	(void)dx0; (void)dy0; (void)dx1; (void)dy1;
	(void)mask; (void)filter;
	blit_calls++;
	return true;
}
static void R_SetDepthTest (qboolean on) { (void)on; }
static void R_SetBlend (qboolean on) { (void)on; }
static void R_SetCull (qboolean on) { (void)on; }
static void R_BindVertexArray (GLuint vao) { (void)vao; }
static void R_UseProgram (GLuint prog) { (void)prog; }
static void R_BindTextureSlot (int unit, GLuint tex)
{
	bind_slot_calls++;
	if (unit == 1 && tex != 0)
		depth_slot_binds++;
	if (unit >= 0 && unit < 4)
		bound_slot[unit] = tex;
}
static void R_SetViewport (int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
static void PP_PushSsrParams (void) { push_calls++; }
static void R_DrawArrays (GLenum mode, GLint first, GLint count)
{
	(void)mode; (void)first; (void)count;
	draw_calls++;
}

static void reset_counters (void)
{
	blit_calls = 0;
	bind_slot_calls = 0;
	depth_slot_binds = 0;
	draw_calls = 0;
	push_calls = 0;
	memset (bound_slot, 0, sizeof (bound_slot));
}
'''

SSR_HARNESS_MAIN = r'''
int main (void)
{
	/* 1. -gpu with unsampleable depth: must bail out before binding depth or drawing */
	reset_counters ();
	fake_gpu = true;
	fake_depth_sampled = false;
	pp_samples = 1;
	ssr_view_valid = true;
	assert (!PP_SsrPass (99));
	assert (!ssr_view_valid);
	assert (depth_slot_binds == 0 && bind_slot_calls == 0 && draw_calls == 0 && blit_calls == 0);

	/* 2. -gpu with MSAA (pp_samples > 1): must bail out without depth blit or draw */
	reset_counters ();
	fake_gpu = true;
	fake_depth_sampled = true;
	pp_samples = 4;
	ssr_view_valid = true;
	assert (!PP_SsrPass (99));
	assert (!ssr_view_valid);
	assert (blit_calls == 0 && depth_slot_binds == 0 && draw_calls == 0);

	/* 3. -gpu with sampleable single-sample depth: runs and unbinds depth slot */
	reset_counters ();
	fake_gpu = true;
	fake_depth_sampled = true;
	pp_samples = 1;
	ssr_view_valid = true;
	assert (PP_SsrPass (99));
	assert (depth_slot_binds == 1 && draw_calls == 1 && push_calls == 1);
	assert (bound_slot[0] == 99 && bound_slot[1] == 0);

	/* 4. GL path (!R_GPU()): unaffected even if RG_DepthSampled() returns false */
	reset_counters ();
	fake_gpu = false;
	fake_depth_sampled = false;
	pp_samples = 1;
	ssr_view_valid = true;
	assert (PP_SsrPass (99));
	assert (depth_slot_binds == 1 && draw_calls == 1);
	assert (bound_slot[1] == 0);

	printf ("PASS: PP_SsrPass behavioral harness (4 cases)\n");
	return 0;
}
'''


def detect_sanitizers(cc: str, td: Path) -> list[str]:
    probe = td / "san_probe.c"
    exe = td / "san_probe"
    probe.write_text("int main(void) { return 0; }\n", encoding="utf-8")
    r = subprocess.run(
        [cc, "-std=gnu99", "-fsanitize=address,undefined", str(probe), "-o", str(exe)],
        capture_output=True,
        text=True,
    )
    if r.returncode == 0:
        r2 = subprocess.run([str(exe)], capture_output=True, text=True)
        if r2.returncode == 0:
            return ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    return []


def run_ssr_harness(cc: str, pp_raw: str, san_flags: list[str]) -> tuple[bool, str]:
    fn = extract_fn(pp_raw, "static qboolean PP_SsrPass (GLuint src_color_tex)")
    with tempfile.TemporaryDirectory(prefix="rg_ssr_vp.") as td:
        src = Path(td) / "ssr_harness.c"
        exe = Path(td) / "ssr_harness"
        src.write_text(SSR_HARNESS_HEAD + "\n" + fn + "\n" + SSR_HARNESS_MAIN, encoding="utf-8")
        cmd = (
            [cc, "-std=gnu99", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             "-DUSE_SDL_GPU", f"-I{ROOT / 'engine/h2shared'}"]
            + san_flags
            + [str(src), "-lm", "-o", str(exe)]
        )
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            return False, f"compile failed:\n{r.stderr}"
        r2 = subprocess.run([str(exe)], capture_output=True, text=True)
        if r2.returncode != 0:
            return False, r2.stdout + r2.stderr
        return True, r2.stdout.strip()


def run_mutants(cc: str, san_flags: list[str], pp_raw: str, vid_raw: str) -> None:
    ssr_anchor = (
        "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"
        "#ifdef USE_SDL_GPU\n\tif (R_GPU () && !RG_DepthSampled ())\n\t\treturn false;\n#endif\n"
    )
    assert ssr_anchor in pp_raw, "PP_SsrPass anchor not found"

    # A. Behavioral C mutants (must fail compiled PP_SsrPass harness)
    c_mutants = [
        ("drop RG_DepthSampled guard in PP_SsrPass",
         ssr_anchor,
         "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"),
        ("drop R_GPU () from RG_DepthSampled guard (breaks GL)",
         ssr_anchor,
         "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"
         "#ifdef USE_SDL_GPU\n\tif (!RG_DepthSampled ())\n\t\treturn false;\n#endif\n"),
        ("drop MSAA R_GPU () guard in PP_SsrPass",
         "\tif (pp_samples > 1)\n\t{\n#ifdef USE_SDL_GPU\n\t\tif (R_GPU ())\n\t\t\treturn false;\n#endif\n\t\tif (!ssr_depth_fbo)",
         "\tif (pp_samples > 1)\n\t{\n\t\tif (!ssr_depth_fbo)"),
    ]
    for desc, old, new in c_mutants:
        assert old in pp_raw, f"C mutant anchor missing: {desc}"
        mut = pp_raw.replace(old, new, 1)
        ok, _ = run_ssr_harness(cc, mut, san_flags)
        if ok:
            raise AssertionError(f"C behavioral mutant escaped: {desc}")

    # B. Wiring mutants (must fail check_wiring)
    wiring_mutants: list[tuple] = [
        ("pp", "drop RG_DepthSampled guard in PP_SsrPass",
         ssr_anchor,
         "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"),
        ("pp", "move RG_DepthSampled guard after R_BindTextureSlot (1, depth)",
         ssr_anchor,
         "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n",
         "\tR_BindTextureSlot (0, src_color_tex);\n\tR_BindTextureSlot (1, depth);",
         "\tR_BindTextureSlot (0, src_color_tex);\n\tR_BindTextureSlot (1, depth);\n"
         "#ifdef USE_SDL_GPU\n\tif (R_GPU () && !RG_DepthSampled ())\n\t\treturn false;\n#endif"),
        ("pp", "drop #ifdef USE_SDL_GPU around RG_DepthSampled guard in PP_SsrPass",
         ssr_anchor,
         "\t\tdepth = ssr_depth_tex;\n\t}\n\telse\n\t\tdepth = pp_depth_tex;\n"
         "\tif (R_GPU () && !RG_DepthSampled ())\n\t\treturn false;\n"),
        ("pp", "drop MSAA R_GPU () guard in PP_SsrPass",
         "\tif (pp_samples > 1)\n\t{\n#ifdef USE_SDL_GPU\n\t\tif (R_GPU ())\n\t\t\treturn false;\n#endif\n\t\tif (!ssr_depth_fbo)",
         "\tif (pp_samples > 1)\n\t{\n\t\tif (!ssr_depth_fbo)"),
        ("pp", "drop DOF/SSR/sunshafts from GL_PostProcess_GPUStatus",
         "Hi-Z, soft particles, SSAO, DOF, SSR and sunshafts off with them",
         "Hi-Z, soft particles and SSAO off with them"),
        ("pp", "drop DOF/SSR/sunshafts from PP_CreateFBO MSAA warning",
         "Hi-Z, soft particles, SSAO, DOF, SSR and sunshafts are off.",
         "Hi-Z, soft particles and SSAO are off."),
        ("vid", "revert VID_SwitchWindow to bare glViewport_fp",
         "\t\tR_SetViewport (0, 0, video.drawable.width, video.drawable.height);",
         "\t\tglViewport_fp (0, 0, video.drawable.width, video.drawable.height);"),
    ]
    for item in wiring_mutants:
        which, desc = item[0], item[1]
        pairs = list(zip(item[2::2], item[3::2]))
        pp_m, vid_m = pp_raw, vid_raw
        for old, new in pairs:
            if which == "pp":
                assert old in pp_m, f"wiring mutant anchor missing: {desc}"
                pp_m = pp_m.replace(old, new, 1)
            else:
                assert old in vid_m, f"wiring mutant anchor missing: {desc}"
                vid_m = vid_m.replace(old, new, 1)
        if not check_wiring(pp_m, vid_m):
            raise AssertionError(f"wiring mutant escaped: {desc}")

    print(
        f"test_rg_ssr_viewport: all {len(c_mutants)} C mutants and "
        f"{len(wiring_mutants)} wiring mutants caught"
    )


def main() -> int:
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")

    pp_raw = GL_PP.read_text(encoding="utf-8")
    vid_raw = GL_VIDSDL.read_text(encoding="utf-8")

    errs = check_wiring(pp_raw, vid_raw)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="rg_ssr_san.") as td:
        san_flags = detect_sanitizers(cc, Path(td))

    ok, msg = run_ssr_harness(cc, pp_raw, san_flags)
    if not ok:
        print(f"FAIL: PP_SsrPass harness:\n{msg}", file=sys.stderr)
        return 1
    print(msg + (" [ASan+UBSan]" if san_flags else ""))

    if "--no-mutants" not in sys.argv:
        run_mutants(cc, san_flags, pp_raw, vid_raw)

    print("PASS: test_rg_ssr_viewport (#77)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
