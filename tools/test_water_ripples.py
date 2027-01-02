#!/usr/bin/env python3
"""Gate test for particle-driven water ripple maps (#1304 W3):
- compiles and runs engine/tests/waterripple_test.c against waterripple.h
- verifies r_water_ripples cvars, drop command, FragParams mirror, unit-3
  binding/release, particle water-impact hooks, and GLSL wobble/highlight wiring
- verifies targeted mutations fail the gate
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "wr_c": "engine/h2shared/gl_waterreflect.c",
    "wr_h": "engine/h2shared/gl_waterreflect.h",
    "uni_c": "engine/h2shared/gl_uniforms.c",
    "warp": "engine/h2shared/gl_warp.c",
    "part": "engine/hexen2/r_part.c",
    "uni_inc": "engine/shaders/uniforms.inc",
    "wr_inc": "engine/shaders/waterreflect.inc",
    "world": "engine/shaders/sworld_frag.glsl",
    "alias": "engine/shaders/salias_frag.glsl",
}
TEST_C = ROOT / "engine/tests/waterripple_test.c"


def check_wiring(src: dict[str, str]) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    req('#include "waterripple.h"' in src["wr_c"], "gl_waterreflect.c must include waterripple.h")
    req('cvar_t\t\tr_water_ripples = {"r_water_ripples", "0", CVAR_ARCHIVE};' in src["wr_c"],
        "r_water_ripples must default to 0 and be CVAR_ARCHIVE")
    req("Cvar_RegisterVariable (&r_water_ripples);" in src["wr_c"],
        "R_WaterReflect_Init must register r_water_ripples")
    req("Cvar_RegisterVariable (&r_water_ripples_damping);" in src["wr_c"],
        "R_WaterReflect_Init must register r_water_ripples_damping")
    req('Cmd_AddCommand ("r_water_ripple_drop", R_WaterRipple_Drop_f);' in src["wr_c"],
        "R_WaterReflect_Init must register r_water_ripple_drop")
    req("WR_RippleDelete ();" in src["wr_c"], "R_WaterReflect_Shutdown must free ripple texture")
    req("WR_RippleBeginFrame ();" in src["wr_c"], "R_WaterReflect_BeginFrame must advance ripples")
    req("R_BindTextureSlot (3, wr_ripple_tex);" in src["wr_c"],
        "R_WaterRipple_Surface must bind wr_ripple_tex on unit 3")
    req("R_BindTextureSlot (3, gl_flat_normal_texture);" in src["wr_c"],
        "R_WaterRipple_Release must restore gl_flat_normal_texture on unit 3")
    req("R_SetWaterRippleU (0.0f, 0.0f, 0.0f, 0.0f);" in src["wr_c"],
        "R_WaterRipple_Release must zero FragParams ripple uniform")

    req("R_SetWaterRippleU (water_ripple[0], water_ripple[1], water_ripple[2], water_ripple[3]);" in src["uni_c"],
        "R_SetWorldFrag must forward water_ripple into FragParams")
    req("ripples = R_WaterRipple_Surface (fa);" in src["warp"] and
        "if (ripples)\n\t\tR_WaterRipple_Release ();" in src["warp"],
        "EmitWaterPolys must bracket draws with R_WaterRipple_Surface / Release")

    req('#include "gl_waterreflect.h"' in src["part"], "r_part.c must include gl_waterreflect.h under GLQUAKE")
    req(src["part"].count("R_WaterRipple_ParticleImpact (p->org,") >= 4,
        "r_part.c must hook rain (angled & vertical), snow, and falling particles into R_WaterRipple_ParticleImpact")

    req("highp vec4 u_fripple;" in src["uni_inc"] and "#define u_water_ripple        u_fripple" in src["uni_inc"],
        "uniforms.inc must declare u_fripple and alias u_water_ripple")
    req("if (u_water_ripple.x > 0.0)" in src["wr_inc"] and "u_texture3" in src["wr_inc"],
        "waterreflect.inc WaterWobble must sample ripple gradient from u_texture3")
    for k in ("world", "alias"):
        req("if (u_water_ripple.x > 0.0)" in src[k] and "if (ripple_hi != 0.0)" in src[k],
            f"{FILES[k]} must apply ripple UV perturbation and crest highlight")

    return errs


def run_unit_test() -> None:
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="waterripple_test.") as td:
        exe = Path(td) / "waterripple_test"
        subprocess.run(
            [cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'engine/h2shared'}",
             str(TEST_C), "-lm", "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def run_mutants(src: dict[str, str]) -> None:
    mutants = [
        ("default r_water_ripples on", "wr_c",
         lambda s: s.replace('{"r_water_ripples", "0", CVAR_ARCHIVE}', '{"r_water_ripples", "1", CVAR_ARCHIVE}')),
        ("drop r_water_ripples registration", "wr_c",
         lambda s: s.replace("Cvar_RegisterVariable (&r_water_ripples);", "")),
        ("drop r_water_ripple_drop cmd", "wr_c",
         lambda s: s.replace('Cmd_AddCommand ("r_water_ripple_drop", R_WaterRipple_Drop_f);', "")),
        ("drop WR_RippleDelete on shutdown", "wr_c",
         lambda s: s.replace("\tWR_RippleDelete ();", "")),
        ("drop WR_RippleBeginFrame", "wr_c",
         lambda s: s.replace("\tWR_RippleBeginFrame ();", "")),
        ("drop unit-3 restore in Release", "wr_c",
         lambda s: s.replace("R_BindTextureSlot (3, gl_flat_normal_texture);", "")),
        ("drop R_SetWorldFrag ripple forward", "uni_c",
         lambda s: s.replace("R_SetWaterRippleU (water_ripple[0], water_ripple[1], water_ripple[2], water_ripple[3]);", "")),
        ("drop EmitWaterPolys ripple release", "warp",
         lambda s: s.replace("if (ripples)\n\t\tR_WaterRipple_Release ();", "")),
        ("drop snow particle ripple hook", "part",
         lambda s: s.replace("R_WaterRipple_ParticleImpact (p->org, 0.2f);", "")),
        ("drop falling particle ripple hook", "part",
         lambda s: s.replace("R_WaterRipple_ParticleImpact (p->org, 0.6f);", "")),
        ("drop waterreflect.inc ripple wobble", "wr_inc",
         lambda s: s.replace("if (u_water_ripple.x > 0.0)", "if (false)")),
        ("drop sworld_frag ripple highlight", "world",
         lambda s: s.replace("if (ripple_hi != 0.0)", "if (false)")),
        ("drop salias_frag ripple highlight", "alias",
         lambda s: s.replace("if (ripple_hi != 0.0)", "if (false)")),
    ]
    for name, key, fn in mutants:
        m = dict(src)
        mutated = fn(m[key])
        assert mutated != m[key], f"mutant {name!r} was a no-op"
        m[key] = mutated
        errs = check_wiring(m)
        if not errs:
            raise AssertionError(f"mutant {name!r} escaped check_wiring")
    print(f"test_water_ripples: all {len(mutants)} wiring mutants caught")


def main() -> int:
    run_unit_test()
    src = {k: (ROOT / v).read_text(encoding="utf-8") for k, v in FILES.items()}
    errs = check_wiring(src)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1
    run_mutants(src)
    print("test_water_ripples: unit and wiring checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
