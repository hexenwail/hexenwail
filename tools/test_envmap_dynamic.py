#!/usr/bin/env python3
"""Gate test + mutants for dynamic cubemap reflections (#185).

1. Compiles and runs engine/tests/envmap_dyn_test.c (strict -Wall -Wextra -Werror)
   to verify cubemap size/face clamping, probe-center and scheduling logic, and
   exact GL 4.6 Spec Table 8.19 projection across all 6 faces.
2. Checks wiring invariants across gl_envmap.c, gl_rmain.c, gl_rmisc.c,
   gl_rsurf.c, gl_vidsdl.c, rg_internal.h, rg_resource.c, rg_target.c and
   rg_frame.c, and verifies every mutant breaks a check.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "envmap": "engine/h2shared/gl_envmap.c",
    "rmain": "engine/hexen2/gl_rmain.c",
    "rmisc": "engine/hexen2/gl_rmisc.c",
    "rsurf": "engine/hexen2/gl_rsurf.c",
    "vidsdl": "engine/h2shared/gl_vidsdl.c",
    "rg_internal": "engine/h2shared/rg_internal.h",
    "rg_resource": "engine/h2shared/rg_resource.c",
    "rg_target": "engine/h2shared/rg_target.c",
    "rg_frame": "engine/h2shared/rg_frame.c",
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

    # Cvars default off and archived; registered in R_EnvMap_Init.
    need(c["envmap"], 'cvar_t r_envmap_dynamic = {"r_envmap_dynamic", "0", CVAR_ARCHIVE};', "gl_envmap.c")
    need(c["envmap"], 'cvar_t r_envmap_size = {"r_envmap_size", "128", CVAR_ARCHIVE};', "gl_envmap.c")
    need(c["envmap"], 'cvar_t r_envmap_faces = {"r_envmap_faces", "1", CVAR_ARCHIVE};', "gl_envmap.c")
    init_fn = body(c["envmap"], r"void R_EnvMap_Init \(void\)")
    for var in ("&r_envmap_dynamic", "&r_envmap_size", "&r_envmap_faces"):
        need(init_fn, f"Cvar_RegisterVariable ({var});", "R_EnvMap_Init")

    # Never sample the dynamic cubemap while rendering into it (feedback loop).
    need(body(c["envmap"], r"qboolean R_EnvMap_DynamicActive \(void\)"),
         "return envmap_dyn_ready && !envmap_capturing && r_envmap_dynamic.integer != 0;",
         "R_EnvMap_DynamicActive")
    need(body(c["envmap"], r"GLuint R_EnvMap_Cube \(void\)"),
         "if (R_EnvMap_DynamicActive () && envmap_dyn_cube) return envmap_dyn_cube;",
         "R_EnvMap_Cube")
    # Dynamic captures stay locked to world axes (yaw 0), not skybox wind.
    need(body(c["envmap"], r"void R_EnvMap_BindAlias \(void\)"),
         "EnvMap_Basis (r_world_matrix, R_EnvMap_DynamicActive () ? 0.0f : sky_box_rot, basis);",
         "R_EnvMap_BindAlias")

    # Teardown on context loss and reset on map load.
    need(c["vidsdl"], "R_EnvMap_Shutdown ();", "gl_vidsdl.c")
    need(body(c["rmisc"], r"void R_NewMap \(void\)"), "R_EnvMap_NewMap ();", "gl_rmisc.c")

    # Bypass Hi-Z GPU cull during cubemap capture.
    need(c["rsurf"], "r_waterpass || r_envmap,", "gl_rsurf.c")

    # Main render integration: viewport, Y-flip, secondary scene guard, probe update.
    setup = body(c["rmain"], r"static void R_SetupGL \(void\)")
    need(setup, "if (R_EnvMap_Capturing ()) R_SetViewport (0, 0, R_EnvMap_DynamicSize (), R_EnvMap_DynamicSize ());",
         "R_SetupGL viewport")
    need(setup, "flip = R_EnvMap_Capturing () ? RF_FLIP_Y :", "R_SetupGL flip")
    scene = body(c["rmain"], r"static void R_RenderScene \(void\)")
    need(scene, "r_waterpass || R_EnvMap_Capturing ()", "R_RenderScene secondary pass")
    need(scene, "if (!R_EnvMap_Capturing ()) R_WaterReflect_Oblique ();", "R_RenderScene oblique guard")
    upd = body(c["rmain"], r"static void R_EnvMap_UpdateDynamic \(void\)")
    need(upd, "if (!r_envmap_dynamic.integer) { R_EnvMap_DisableDynamic (); return; }", "R_EnvMap_UpdateDynamic disable")
    need(upd, "r_oldviewleaf = NULL; r_viewleaf = NULL;", "R_EnvMap_UpdateDynamic PVS restore")
    need(upd, "r_framecount = saved_framecount;", "R_EnvMap_UpdateDynamic framecount restore")
    need(body(c["rmain"], r"void R_RenderView \(void\)"),
         "case RF_SCENE: R_EnvMap_UpdateDynamic (); R_RenderScene (); break;",
         "R_RenderView hook")

    # SDL_GPU cube-face color target support.
    need(c["rg_internal"], "int clayer[RG_MAX_COLOR];", "rg_internal.h")
    need(c["rg_resource"], "else if (!pixels && (ttype == RG_TT_2D || ttype == RG_TT_CUBE))", "rg_resource.c")
    need(c["rg_target"], "textarget >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && textarget <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z",
         "rg_target.c")
    need(c["rg_target"], "RG_Res_RenderTarget (RGTG_Color (f, i), SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, f->clayer[i],",
         "rg_target.c complete")
    need(c["rg_frame"], "ct[i].layer_or_depth_plane = (Uint32) rgf_tgt.clayer[i];", "rg_frame.c")
    return errs


MUTANTS = [
    ("envmap", '{"r_envmap_dynamic", "0", CVAR_ARCHIVE}', '{"r_envmap_dynamic", "1", CVAR_ARCHIVE}'),
    ("envmap", "Cvar_RegisterVariable (&r_envmap_dynamic);", ";"),
    ("envmap", "return envmap_dyn_ready && !envmap_capturing && r_envmap_dynamic.integer != 0;",
     "return envmap_dyn_ready && r_envmap_dynamic.integer != 0;"),
    ("envmap", "R_EnvMap_DynamicActive () ? 0.0f : sky_box_rot", "sky_box_rot"),
    ("vidsdl", "R_EnvMap_Shutdown ();", ";"),
    ("rmisc", "R_EnvMap_NewMap ();", ";"),
    ("rsurf", "r_waterpass || r_envmap,", "r_waterpass,"),
    ("rmain", "flip = R_EnvMap_Capturing () ? RF_FLIP_Y :", "flip = R_EnvMap_Capturing () ? RF_NORMAL :"),
    ("rmain", "if (!R_EnvMap_Capturing ())\n\t\t\t\tR_WaterReflect_Oblique ();", "R_WaterReflect_Oblique ();"),
    ("rmain", "r_oldviewleaf = NULL;\n\tr_viewleaf = NULL;", ";"),
    ("rmain", "r_framecount = saved_framecount;", ";"),
    ("rmain", "R_EnvMap_UpdateDynamic ();", ";"),
    ("rg_resource", "ttype == RG_TT_2D || ttype == RG_TT_CUBE", "ttype == RG_TT_2D"),
    ("rg_target", "SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, f->clayer[i],",
     "SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, -1,"),
    ("rg_frame", "ct[i].layer_or_depth_plane = (Uint32) rgf_tgt.clayer[i];", ";"),
]


def run_c_unit_test() -> None:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler found on PATH")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "envmap_dyn_test"
        cmd = [
            cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'engine/h2shared'}",
            str(ROOT / "engine/tests/envmap_dyn_test.c"),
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
        print(f"PASS dynamic cubemap reflections (#185); {len(MUTANTS)} mutants caught")
    else:
        print("PASS dynamic cubemap reflections (#185)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
