#!/usr/bin/env python3
"""Gate test + mutants for skyrooms (#1304 S1).

1. Compiles and runs engine/tests/skyroom_math_test.c (-Wall -Wextra -Werror).
2. Verifies wiring invariants across gl_sky.h, gl_sky.c, gl_rmain.c and
   gl_rsurf.c, and checks that every planted mutant fails.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "skyh": "engine/h2shared/gl_sky.h",
    "skyc": "engine/h2shared/gl_sky.c",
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

    # Public declarations and cvars.
    need(c["skyh"], "extern qboolean r_skyroom_pass;", "gl_sky.h")
    need(c["skyh"], "extern qboolean r_skyroom_active;", "gl_sky.h")
    need(c["skyc"], 'cvar_t r_skyroom = {"r_skyroom", "1", CVAR_ARCHIVE};', "gl_sky.c")
    need(c["skyc"], 'cvar_t skyroom = {"skyroom", "", CVAR_NONE};', "gl_sky.c")

    sky_init = body(c["skyc"], r"void Sky_Init \(void\)")
    need(sky_init, "Cvar_RegisterVariable (&r_skyroom);", "Sky_Init")
    need(sky_init, "Cvar_RegisterVariable (&skyroom);", "Sky_Init")

    sky_new = body(c["skyc"], r"void Sky_NewMap \(void\)")
    need(sky_new, "memset (&skyroom_map_cfg, 0, sizeof(skyroom_map_cfg));", "Sky_NewMap")
    need(sky_new, 'if (!strcmp("skyroom", key)) SKYROOM_Parse (value, &skyroom_map_cfg);', "Sky_NewMap")

    sky_draw = body(c["skyc"], r"void Sky_DrawSky \(void\)")
    need(sky_draw, "if (r_skyroom_active) return;", "Sky_DrawSky")

    # Skyroom pass in gl_rmain.c.
    sr = body(c["rmain"], r"static qboolean R_DrawSkyRoom \(void\)")
    need(sr, "if (!Sky_SkyroomEnabled () || r_fastsky.value || r_skyroom_pass || mirror || r_waterpass || r_envmap || !cl.worldmodel || !cl.worldmodel->has_sky_surf)",
         "R_DrawSkyRoom guard")
    need(sr, "if (!leaf || leaf->contents == CONTENTS_SOLID)", "R_DrawSkyRoom solid guard")
    need(sr, "r_skyroom_pass = true;", "R_DrawSkyRoom pass flag")
    need(sr, "r_skyroom_pass = false;", "R_DrawSkyRoom pass clear")
    need(sr, "R_ClearBuffers (GL_DEPTH_BUFFER_BIT | (have_stencil ? GL_STENCIL_BUFFER_BIT : 0));",
         "R_DrawSkyRoom depth+stencil clear")

    rv = body(c["rmain"], r"void R_RenderView \(void\)")
    need(rv, "r_skyroom_active = R_DrawSkyRoom (); R_RenderScene (); r_skyroom_active = false;",
         "R_RenderView RF_SCENE")

    # World draw guards in gl_rsurf.c.
    chains = body(c["rsurf"], r"static void DrawTextureChains \(entity_t \*e\)")
    need(chains, "if ((have_stencil || r_skyroom_active) && R_AnySkyChain ())",
         "DrawTextureChains sky depth pass")
    need(chains, "if (r_skyroom_active) { t->texturechain = NULL; continue; }",
         "DrawTextureChains skip sky fill when skyroom active")

    dw = body(c["rsurf"], r"void R_DrawWorld \(void\)")
    need(dw, "r_waterpass || r_envmap || r_skyroom_pass,", "R_DrawWorld Hi-Z bypass")
    return errs


MUTANTS = [
    ("skyc", "Cvar_RegisterVariable (&r_skyroom);", ";"),
    ("skyc", "Cvar_RegisterVariable (&skyroom);", ";"),
    ("skyc", "memset (&skyroom_map_cfg, 0, sizeof(skyroom_map_cfg));", ";"),
    ("skyc", 'if (!strcmp("skyroom", key))\n\t\t\tSKYROOM_Parse (value, &skyroom_map_cfg);', ";"),
    ("skyc", "if (r_skyroom_active)\n\t\treturn;", ";"),
    ("rmain", "r_skyroom_pass = true;", "r_skyroom_pass = false;"),
    ("rmain", "if (!leaf || leaf->contents == CONTENTS_SOLID)", "if (!leaf)"),
    ("rmain", "R_ClearBuffers (GL_DEPTH_BUFFER_BIT | (have_stencil ? GL_STENCIL_BUFFER_BIT : 0));", ";"),
    ("rmain", "r_skyroom_active = R_DrawSkyRoom ();", "r_skyroom_active = false;"),
    ("rsurf", "if ((have_stencil || r_skyroom_active) && R_AnySkyChain ())",
     "if (have_stencil && R_AnySkyChain ())"),
    ("rsurf", "if (r_skyroom_active)\n\t\t\t{\n\t\t\t\tt->texturechain = NULL;\n\t\t\t\tcontinue;\n\t\t\t}", ""),
    ("rsurf", "r_waterpass || r_envmap || r_skyroom_pass,", "r_waterpass || r_envmap,"),
]


def run_c_unit_test() -> None:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "skyroom_math_test"
        cmd = [
            cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'engine/h2shared'}",
            str(ROOT / "engine/tests/skyroom_math_test.c"),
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
    print(f"PASS skyroom (#1304 S1): math unit tests + wiring ({len(MUTANTS)} mutants caught)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
