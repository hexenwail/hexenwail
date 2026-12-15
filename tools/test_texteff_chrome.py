#!/usr/bin/env python3
"""jsHexen2 TextEff shine, overlay and chrome are wired where they must be (#809).

The rules themselves (which texture gets which class, which model which
chrome category, the uv maths) are gate-tested in C by
engine/tests/texteff_test.c.  This checks what spans files and fails silently
at run time:

  * the uv maths: texteff.inc's ShinyUV / ChromeUV and texteff.c's
    TextEff_ShinyUV / TextEff_ChromeUV spell the same expressions (the
    immediate alias path computes the chrome uv on the CPU, the skeletal stage
    on the GPU, and the two must draw the same model the same way);
  * off means off: every new statement in the world and alias fragment stages
    is inside a branch on its own uniform (u_shiny.x, u_rusty, u_alias_chrome),
    so with the effects off, or without the pack, the frame is the one master
    drew -- the expression shapes are pinned, as #808 pinned the caustics;
  * the sampler budget: the shine and overlay samplers exist only in the
    non-OIT world stages (#ifndef OIT), the world OIT stage stays at 15 of
    SDL_GPU's 16 sampler slots (gl_progid_refl.h), every fragment stage fits
    in 16, and the Vulkan numbering is dense;
  * units: shine 16, overlay 17, inside RT_MAX_TEXTURE_UNITS, used by no other
    unit constant, and set for every program that declares the samplers;
  * cvars: every jsHexen2 shine / rusty / chrome name in the exe is the
    Cvar_RegisterAlias of exactly one Hexenwail cvar, with the same default;
    the exe's defaults are kept except the three master switches, which are
    off; the per-group arrays are in the order of the enums that index them;
  * wiring: every world path that binds a texture binds its shine
    (GL_BindMaterialMaps, the MDI cull path, the instanced brush pass, the
    immediate batch path), R_SetWorldFrag carries the per-texture members,
    every alias flush binds the entity's chrome, R_DrawAliasModel sets and
    clears it around the right passes, the instanced path keeps chrome
    entities out, the skeletal path passes the eye, the immediate paths stream
    the uv, Mod_LoadTextures classifies every texture, R_TextEff_Apply loads
    the twelve maps.

  test_texteff_chrome.py [--root DIR]

--root reads another tree, which is how the mutants in the PR were run.
"""
import argparse
from pathlib import Path
import re
import sys

ap = argparse.ArgumentParser()
ap.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
ROOT = Path(ap.parse_args().root)
errors = []


def read(p):
    return (ROOT / p).read_text()


def strip(t):
    """Comments out, line structure kept."""
    t = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), t, flags=re.S)
    return re.sub(r"//[^\n]*", "", t)


def body_of(text, signature):
    m = re.search(signature, text)
    if not m:
        return None
    i = text.index("{", m.end())
    depth = 0
    for j in range(i, len(text)):
        depth += {"{": 1, "}": -1}.get(text[j], 0)
        if depth == 0:
            return text[i:j + 1]
    return None


def squash(t):
    return re.sub(r"\s+", "", t)


def need(text, what, where):
    """`what` must appear in `text`, whitespace aside."""
    if text is None:
        errors.append(f"{where}: not found")
        return False
    if squash(what) not in squash(text):
        errors.append(f"{where}: missing `{what}`")
        return False
    return True


TEXTEFF_C = strip(read("engine/h2shared/texteff.c"))
INC = strip(read("engine/shaders/texteff.inc"))
GL_TEXTEFF = strip(read("engine/h2shared/gl_texteff.c"))
GL_TEXTEFF_H = strip(read("engine/h2shared/gl_texteff.h"))

# ------------------------------------------------------------------ uv maths
shiny_glsl = body_of(INC, r"\bShinyUV\s*\(")
shiny_c = body_of(TEXTEFF_C, r"void\s+TextEff_ShinyUV\s*\(")
for e in ("highp vec3 r = 2.0 * d * n - 0.2 * v;",
          "if (params.z > 0.5) r = normalize(r);",
          "highp vec3 a = abs(roundEven(n));",
          "(dot(r, n.yzx) * f + (1.0 - f)) * params.x",
          "((1.0 - f) - dot(r, a.zxy) * f) * params.x"):
    need(shiny_glsl, e, "texteff.inc ShinyUV")
for e in ("r[i] = 2.0f * d * normal[i] - 0.2f * v[i];",
          "a[i] = fabsf (TextEff_RoundEven (normal[i]));",
          "out[0] = ((r[0] * normal[1] + r[1] * normal[2] + r[2] * normal[0]) * f + (1.0f - f)) * scale;",
          "out[1] = ((1.0f - f) - (r[0] * a[2] + r[1] * a[0] + r[2] * a[1]) * f) * scale;"):
    need(shiny_c, e, "texteff.c TextEff_ShinyUV")
chrome_glsl = body_of(INC, r"\bChromeUV\s*\(")
chrome_c = body_of(TEXTEFF_C, r"void\s+TextEff_ChromeUV\s*\(")
for e in ("highp vec3 v = normalize(eye - pos);",
          "highp float ry = 2.0 * d * n.y - 0.2 * v.y;",
          "highp float rz = 2.0 * d * n.z - 0.2 * v.z;",
          "(ry + 1.0) * 0.5 * scale + drift.x",
          "(0.5 - rz * 0.5) * scale + drift.y"):
    need(chrome_glsl, e, "texteff.inc ChromeUV")
for e in ("v[i] = eye[i] - pos[i];",
          "ry = 2.0f * d * normal[1] - 0.2f * v[1];",
          "rz = 2.0f * d * normal[2] - 0.2f * v[2];",
          "out[0] = (ry + 1.0f) * 0.5f * scale + drift[0];",
          "out[1] = (0.5f - rz * 0.5f) * scale + drift[1];"):
    need(chrome_c, e, "texteff.c TextEff_ChromeUV")

# ------------------------------------------------------------ off means off
WORLD = {"sworld_frag": strip(read("engine/shaders/sworld_frag.glsl")),
         "sworld_opaque_frag": strip(read("engine/shaders/sworld_opaque_frag.glsl"))}
for name, src in WORLD.items():
    main = body_of(src, r"void\s+main\s*\(\s*\)")
    if not main:
        errors.append(f"{name}: no main")
        continue
    # every use of the new samplers / the shine is inside its own branch
    for m in re.finditer(r"texture\s*\(\s*u_shinytex", main):
        pre = main[:m.start()]
        if pre.rfind("if (u_shiny.x > 0.0 && u_lightdebug.y < 0.5) {") < pre.rfind("}") and \
                pre.rfind("if (u_shiny.x > 0.0 && u_lightdebug.y < 0.5) {") < 0:
            errors.append(f"{name}: u_shinytex read outside `if (u_shiny.x > 0.0 ...)`")
    need(main, "if (u_shiny.x > 0.0 && u_lightdebug.y < 0.5) {", name)
    need(main, "if (u_rusty > 0.0 && u_lightdebug.y < 0.5) {", name)
    need(main, "if (u_shiny.x > 0.0) color.rgb *= shine;", name)
    if len(re.findall(r"color\.rgb\s*\*=\s*shine", main)) != 1:
        errors.append(f"{name}: `color.rgb *= shine` must appear once, under its gate")
    # the overlay only ever changes tex inside the u_rusty branch
    br = re.search(r"if \(u_rusty > 0\.0 && u_lightdebug\.y < 0\.5\) \{(.*?)\}", main, re.S)
    if not br or "tex.rgb = mix(tex.rgb, rust.rgb, rust.a);" not in br.group(1):
        errors.append(f"{name}: the overlay blend must sit inside its u_rusty branch")
    if len(re.findall(r"tex\.rgb\s*=\s*mix\s*\(\s*tex\.rgb\s*,\s*rust", main)) != 1:
        errors.append(f"{name}: one overlay blend, under its gate")
    # the shine is applied after the fullbright and gloss adds, before the caustics
    i_fb = main.find("color.rgb += matspec;")
    i_sh = main.find("color.rgb *= shine;")
    i_ca = main.rfind("if (u_caustics.x > 0.0)")   # the apply, after the fetch
    if not (0 <= i_fb < i_sh < i_ca):
        errors.append(f"{name}: the shine must multiply after `+= matspec` and before the caustics")
    # derivatives before any discard
    i_dx = main.find("dFdx(v_localview)")
    i_disc = main.find("discard")
    if i_dx < 0 or (i_disc >= 0 and i_dx > i_disc):
        errors.append(f"{name}: the face normal's derivatives must be taken before the discard")

alias = strip(read("engine/shaders/salias_frag.glsl"))
amain = body_of(alias, r"void\s+main\s*\(\s*\)")
need(amain, "if (u_alias_chrome > 0.0) chrome = texture(u_chrometex, v_chromeuv).rgb * u_alias_chrome;",
     "salias_frag")
need(amain, "if (u_alias_chrome > 0.0) color.rgb *= chrome;", "salias_frag")
if amain and len(re.findall(r"color\.rgb\s*\*=\s*chrome", amain)) != 1:
    errors.append("salias_frag: `color.rgb *= chrome` must appear once, under its gate")
if amain:
    i_disc = amain.find("discard")
    i_tex = amain.find("texture(u_chrometex")
    if i_tex < 0 or i_tex > i_disc:
        errors.append("salias_frag: the chrome map must be read before the discard")
    i_ms = amain.find("color.rgb += matspec;")
    i_ch = amain.find("color.rgb *= chrome;")
    i_ca = amain.find("if (u_alias_caustics.x > 0.0) {", i_ms)
    if not (0 <= i_ms < i_ch < i_ca):
        errors.append("salias_frag: the chrome must multiply after `+= matspec`, before the caustics")

# With #809's statements taken back out, both world stages hash to #808's
# pins: everything else in them is token for token what #812 merged, on both
# tiers.  (test_world_frag_block.py's own GOLDEN pins the whole of the new
# bodies.)  Its digest is run on a scratch copy holding the stripped stages.
PINS_808 = {("sworld_frag", "desk"): "6010ea620a1de7d2", ("sworld_frag", "es"): "63a8203080034e3f",
            ("sworld_opaque_frag", "desk"): "4ae31170468ea0a8", ("sworld_opaque_frag", "es"): "5ea61d52043e7a17"}


def strip809(s, oit):
    s = s.replace('#include "texteff.inc"\n', "")
    s, k1 = re.subn(r"(#ifndef OIT\n)?    /\* jsHexen2 TextEff shine and overlay \(#809\).*?"
                    r"        tex\.rgb = mix\(tex\.rgb, rust\.rgb, rust\.a\);\n    \}\n(#endif\n)?", "", s, flags=re.S)
    s, k2 = re.subn(r"(#ifndef OIT\n)?    /\* The shine multiplies everything.*?color\.rgb \*= shine;\n(#endif\n)?",
                    "", s, flags=re.S)
    return s, k1 == 1 and k2 == 1


def check_808_pins():
    import shutil
    import subprocess
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        for d in ("engine/shaders", "engine/h2shared", "tools"):
            shutil.copytree(ROOT / d, t / d)
        for f in ("sworld_frag", "sworld_opaque_frag"):
            p = t / f"engine/shaders/{f}.glsl"
            s, ok = strip809(p.read_text(), f == "sworld_frag")
            if not ok:
                errors.append(f"{f}: cannot find #809's fetch and apply blocks to strip (the gate pins their text)")
                return
            p.write_text(s)
        r = subprocess.run([sys.executable, "-I", str(t / "tools/test_world_frag_block.py"), "--golden"],
                           capture_output=True, text=True)
        got = {(m.group(1), m.group(2)): m.group(3) for m in
               re.finditer(r"\('(\w+)', '(\w+)'\) ([0-9a-f]{16})", r.stdout)}
        for k, want in PINS_808.items():
            if got.get(k) != want:
                errors.append(f"{k[0]} ({k[1]}) without #809's statements hashes to {got.get(k)}, #808 pinned "
                              f"{want}: something outside the u_shiny / u_rusty branches changed")


check_808_pins()

# ------------------------------------------------------------ sampler budget
for name, src in WORLD.items():
    raw = read(f"engine/shaders/{name}.glsl")
    decl = [m.start() for m in re.finditer(r"FRAG_TEX\((\d+)\) uniform sampler2D u_(shiny|rusty)tex;", raw)]
    if len(decl) != 2:
        errors.append(f"{name}: want u_shinytex and u_rustytex declared once each")
    slots = sorted(int(m.group(1)) for m in re.finditer(r"FRAG_TEX\((\d+)\) uniform \w+ \w*\s*u_(shiny|rusty)tex", raw))
    if slots != [11, 12]:
        errors.append(f"{name}: shine and overlay samplers at {slots}, want [11, 12] after the 0..10 block")
src = read("engine/shaders/sworld_frag.glsl")
m = re.search(r"#ifndef OIT\s*\nFRAG_TEX\(11\) uniform sampler2D u_shinytex;\s*\nFRAG_TEX\(12\) uniform sampler2D u_rustytex;\s*\n#endif", src)
if not m:
    errors.append("sworld_frag: the shine and overlay samplers must be under #ifndef OIT (the OIT stage is at 15 of 16)")
if not re.search(r"#ifdef OIT\s*\n#define LIGHTGRID_SSBO_SLOT 12\s*\n#else\s*\n#define LIGHTGRID_SSBO_SLOT 14", src):
    errors.append("sworld_frag: LIGHTGRID_SSBO_SLOT must be 12 under OIT, 14 (13 samplers + u_lightgrid) without")
if not re.search(r"#define LIGHTGRID_SSBO_SLOT 14\b", read("engine/shaders/sworld_opaque_frag.glsl")):
    errors.append("sworld_opaque_frag: LIGHTGRID_SSBO_SLOT must be 14 (13 samplers + u_lightgrid)")
if not re.search(r"FRAG_TEX\(5\) uniform sampler2D u_chrometex;", read("engine/shaders/salias_frag.glsl")):
    errors.append("salias_frag: u_chrometex must be FRAG_TEX(5), with the both-tier samplers")
for want in (r"FRAG_TEX\(6\) uniform highp samplerCubeArrayShadow u_dlshadowmap;", r"#define OIT_TEX0 7\b",
             r"#define LIGHTGRID_SSBO_SLOT 8\b"):
    if not re.search(want, read("engine/shaders/salias_frag.glsl")):
        errors.append(f"salias_frag: after u_chrometex, want `{want}`")
refl = read("engine/h2shared/gl_progid_refl.h")
rows = {m.group(1): int(m.group(2)) for m in
        re.finditer(r'\{\s*"([\w.]+\.frag)",\s*RPROG_REFL_FRAGMENT,\s*(\d+),', refl)}
for blob, want in (("sworld_oit.frag", 15), ("sworld.frag", 13), ("sworld_opaque.frag", 13),
                   ("salias.frag", 7), ("salias_oit.frag", 11)):
    if rows.get(blob) != want:
        errors.append(f"gl_progid_refl.h: {blob} has {rows.get(blob)} samplers, want {want} "
                      "(regenerate with tools/gen_program_reflection.py)")
for blob, n in rows.items():
    if n > 16:
        errors.append(f"gl_progid_refl.h: {blob} uses {n} samplers, SDL_GPU allows 16 per stage")

# --------------------------------------------------------------------- units
units = {m.group(1): int(m.group(2)) for m in re.finditer(r"#define\s+(\w+_TMU\w*)\s+(\d+)\b",
         "\n".join(strip(read(f)) for f in ("engine/h2shared/gl_texteff.h", "engine/h2shared/gl_shader.h",
                                             "engine/h2shared/gl_shadow.h", "engine/h2shared/gl_lightcluster.h")))}
if units.get("TEXEFF_SHINY_TMU") != 16 or units.get("TEXEFF_RUSTY_TMU") != 17:
    errors.append(f"gl_texteff.h: shine / overlay units {units.get('TEXEFF_SHINY_TMU')}, "
                  f"{units.get('TEXEFF_RUSTY_TMU')}, want 16 and 17")
for k, v in units.items():
    if k not in ("TEXEFF_SHINY_TMU", "TEXEFF_RUSTY_TMU") and v in (16, 17):
        errors.append(f"{k} is {v}: units 16 and 17 belong to the TextEff shine and overlay")
cap = re.search(r"#define\s+RT_MAX_TEXTURE_UNITS\s+(\d+)", read("engine/h2shared/gl_texbind.h"))
if not cap or int(cap.group(1)) <= 17:
    errors.append("gl_texbind.h: RT_MAX_TEXTURE_UNITS must cover unit 17")
init = body_of(GL_TEXTEFF, r"void\s+R_TextEff_InitProgram\s*\(")
for name, unit in (("u_shinytex", "TEXEFF_SHINY_TMU"), ("u_rustytex", "TEXEFF_RUSTY_TMU"),
                   ("u_chrometex", "TEXEFF_SHINY_TMU")):
    need(init, f'R_ProgramSamplerUnit (program, loc, "{name}", {unit});', "R_TextEff_InitProgram")

# --------------------------------------------------------------------- cvars
def cvar_arrays(text):
    out = {}
    for m in re.finditer(r"cvar_t\s+(\w+)\s*\[[^\]]*\]\s*=\s*\{(.*?)\n\};", text, re.S):
        out[m.group(1)] = re.findall(r'\{\s*"([^"]+)"\s*,\s*"([^"]*)"', m.group(2))
    return out


def cvar_scalars(text):
    return {m.group(1): (m.group(2), m.group(3)) for m in
            re.finditer(r'cvar_t\s+(\w+)\s*=\s*\{\s*"([^"]+)"\s*,\s*"([^"]*)"', text)}


arrays = cvar_arrays(GL_TEXTEFF)
scalars = cvar_scalars(GL_TEXTEFF)
pairs = {}   # jsHexen2 name -> (hexenwail name, alias default, target default)
for m in re.finditer(r"Cvar_RegisterAlias\s*\(\s*&(\w+)(\s*\[\s*i\s*\])?\s*,\s*&(\w+)(\s*\[\s*i\s*\])?\s*\)", GL_TEXTEFF):
    a, ai, t, ti = m.groups()
    if bool(ai) != bool(ti):
        errors.append(f"Cvar_RegisterAlias (&{a}{ai or ''}, &{t}{ti or ''}): index one side only")
        continue
    if ai:
        if a not in arrays or t not in arrays:
            errors.append(f"alias array {a} / {t}: no declaration")
            continue
        if len(arrays[a]) != len(arrays[t]):
            errors.append(f"alias array {a} has {len(arrays[a])} names, {t} {len(arrays[t])}")
        for (an, ad), (tn, td) in zip(arrays[a], arrays[t]):
            pairs[an] = (tn, ad, td)
    elif a in scalars and t in scalars:
        pairs[scalars[a][0]] = (scalars[t][0], scalars[a][1], scalars[t][1])

# The exe's names and defaults (jsHexen2.exe's cvar_t table at 0x4b91d8 ..
# 0x4b9580), and the Hexenwail name each must alias.  The three master
# switches default to 1 in the exe and to 0 here: they change the look.
EXE = {
    "gl_shinytexture": ("r_shiny", "1"), "gl_shinynormalize": ("r_shiny_normalize", "1"),
    "gl_shinydistancefactor": ("r_shiny_distance", "0.5"),
    "gl_shinyalpha": ("r_shiny_alpha", "0.6"), "gl_shinycrackedalpha": ("r_shiny_cracked_alpha", "0.5"),
    "gl_shinymetalalpha": ("r_shiny_metal_alpha", "0.9"),
    "gl_shinymetalrustedalpha": ("r_shiny_rusted_alpha", "0.6"),
    "gl_shinyglassalpha": ("r_shiny_glass_alpha", "0.6"),
    "gl_shinyscale": ("r_shiny_scale", "2.0"), "gl_shinycrackedscale": ("r_shiny_cracked_scale", "1.0"),
    "gl_shinymetalscale": ("r_shiny_metal_scale", "6.0"),
    "gl_shinymetalrustedscale": ("r_shiny_rusted_scale", "4.0"),
    "gl_shinyglassscale": ("r_shiny_glass_scale", "8.0"),
    "gl_rustytexture": ("r_rusty", "1"), "gl_rustyscale": ("r_rusty_scale", "0.5"),
    "gl_rustyglassscale": ("r_rusty_glass_scale", "0.5"), "gl_rustymetalscale": ("r_rusty_metal_scale", "1"),
    "gl_alias_chrome": ("r_chrome", "1"),
    "gl_power_chrome": ("r_chrome_power", "0.8"), "gl_weapon_chrome": ("r_chrome_weapon", "0.8"),
    "gl_bonus_chrome": ("r_chrome_bonus", "0.8"), "gl_monster_chrome": ("r_chrome_monster", "0.8"),
    "gl_player_chrome": ("r_chrome_player", "0.8"), "gl_interior_chrome": ("r_chrome_interior", "0.8"),
    "gl_powerup_chromescale": ("r_chrome_scale_powerup", "1.4"),
    "gl_weapon_chromescale": ("r_chrome_scale_weapon", "8"),
    "gl_bonus_chromescale": ("r_chrome_scale_bonus", "0.1"),
    "gl_monster_chromescale": ("r_chrome_scale_monster", "0.2"),
    "gl_monstertoxic_chromescale": ("r_chrome_scale_monstertoxic", "0.1"),
    "gl_monstershined_chromescale": ("r_chrome_scale_monstershined", "0.2"),
    "gl_monsterwater_chromescale": ("r_chrome_scale_monsterwater", "0.1"),
    "gl_statue_chromescale": ("r_chrome_scale_statue", "0.3"),
    "gl_arcyellow_chromescale": ("r_chrome_scale_arcyellow", "0.2"),
    "gl_interior_chromescale": ("r_chrome_scale_interior", "0.1"),
    "gl_playerwpn_chromescale": ("r_chrome_scale_playerwpn", "0.2"),
    "gl_pazzles_chromescale": ("r_chrome_scale_puzzle", "0.5"),
    "gl_health_chromescale": ("r_chrome_scale_health", "0.12"),
    "gl_blumana_chromescale": ("r_chrome_scale_blumana", "1"),
    "gl_redmana_chromescale": ("r_chrome_scale_redmana", "1"),
    "gl_grnmana_chromescale": ("r_chrome_scale_grnmana", "1"),
}
MASTER = {"r_shiny", "r_rusty", "r_chrome"}
for js, (hw, d) in EXE.items():
    if js not in pairs:
        errors.append(f"jsHexen2 cvar {js} is not registered as an alias")
        continue
    got, ad, td = pairs[js]
    if got != hw:
        errors.append(f"{js} aliases {got}, want {hw}")
    want = "0" if hw in MASTER else d
    if float(td) != float(want):
        errors.append(f"{hw} defaults to {td}, want {want}" + (" (off: it changes the look)" if hw in MASTER else
                                                              f" (jsHexen2's {js})"))
    if ad != td:
        errors.append(f"alias {js} initializer '{ad}' differs from {hw}'s default '{td}'")
for js in pairs:
    if js.startswith(("gl_shiny", "gl_rusty")) or "chrome" in js:
        if js not in EXE:
            errors.append(f"unexpected alias {js}")

# the arrays are indexed by enums: their order must be the enums'
texteff_h = strip(read("engine/h2shared/texteff.h"))


def enum_names(prefix):
    return [m.group(1) for m in re.finditer(r"\b(%s\w+)\s*[,=\n]" % prefix, texteff_h)
            if not m.group(1).endswith(("_GROUPS", "_NONE", "_COUNT"))]


ORDER = {
    "r_shiny_alpha": ([n for n in enum_names("TEXEFF_SHINY_") if n != "TEXEFF_SHINY_TMU"],
                      {"GLASS": "glass", "METAL": "metal", "RUSTED": "rusted", "CRACKED": "cracked", "STONE": ""}),
    "r_shiny_scale": ([n for n in enum_names("TEXEFF_SHINY_") if n != "TEXEFF_SHINY_TMU"],
                      {"GLASS": "glass", "METAL": "metal", "RUSTED": "rusted", "CRACKED": "cracked", "STONE": ""}),
    "r_rusty_scale": ([n for n in enum_names("TEXEFF_RUSTY_") if n != "TEXEFF_RUSTY_TMU"],
                      {"GLASS": "glass", "METAL": "metal", "STONE": ""}),
    "r_chrome_group": (enum_names("TEXEFF_CHROMEGROUP_"),
                       {"POWER": "power", "WEAPON": "weapon", "BONUS": "bonus", "MONSTER": "monster",
                        "INTERIOR": "interior", "PLAYER": "player"}),
}
for arr, (enums, word) in ORDER.items():
    names = [n for n, _ in arrays.get(arr, [])]
    if len(names) != len(enums):
        errors.append(f"{arr} has {len(names)} entries, its enum {len(enums)}")
        continue
    for n, e in zip(names, enums):
        w = word[e.rsplit("_", 1)[1]]
        if (w and f"_{w}_" not in n and not n.endswith(f"_{w}")) or (not w and n.count("_") != 2):
            errors.append(f"{arr}: entry {n} is not {e}'s")
scale_names = re.search(r"texeff_chrome_scale_names\s*\[[^\]]*\]\s*=\s*\{(.*?)\};", TEXTEFF_C, re.S)
scale_names = re.findall(r'"(\w+)"', scale_names.group(1)) if scale_names else []
got = [n for n, _ in arrays.get("r_chrome_scale", [])]
want = ["r_chrome_scale_" + ("puzzle" if n == "pazzles" else n) for n in scale_names]
if got != want or len(got) != 16:
    errors.append(f"r_chrome_scale order {got} != texeff.c's scale names {want}")
for i, n in enumerate(scale_names):
    js = [a for a, _ in cvar_arrays(GL_TEXTEFF).get("alias_gl_chrome_scale", [])]
    if i >= len(js) or js[i] != f"gl_{n}_chromescale":
        errors.append(f"alias_gl_chrome_scale[{i}] must be gl_{n}_chromescale")

# --------------------------------------------------------------------- wiring
rsurf = strip(read("engine/hexen2/gl_rsurf.c"))
rmain = strip(read("engine/hexen2/gl_rmain.c"))
need(body_of(rsurf, r"static inline void GL_BindMaterialMaps\s*\("), "R_TextEff_BindWorldTexture (t);",
     "GL_BindMaterialMaps")
need(body_of(rsurf, r"static inline void GL_BindMaterialDefaults\s*\("),
     "R_TextEff_BindWorldClass (TEXEFF_SURF_NONE);", "GL_BindMaterialDefaults")
if len(re.findall(r"R_TextEff_BindWorldTexture\s*\(\s*tt\s*\)", rsurf)) < 2:
    errors.append("gl_rsurf.c: the immediate batch path binds each chain's shine (both binds)")
wc = body_of(strip(read("engine/h2shared/gl_worldcull.c")), r"void\s+R_DrawWorldCulled\s*\(")
wcl = re.search(r"for \(i = 0; i < cull_num_buckets; i\+\+\)\s*\{(.*?)R_DrawElementsIndirect", wc or "", re.S)
need(wcl.group(1) if wcl else None, "R_TextEff_BindWorldTexture (t);", "R_DrawWorldCulled's bucket loop")
need(body_of(rmain, r"static void R_DispatchBrushInstancedPass\s*\("),
     "R_TextEff_BindWorldClass (keys[i].texeff_class);", "R_DispatchBrushInstancedPass")
if len(re.findall(r"wsk->texeff_class\s*=\s*t->texeff_class;", rmain)) != 2:
    errors.append("gl_rmain.c: both brush key builders must record the texture's class")
need(body_of(rmain, r"static void R_DrawSkyBox|void R_DrawSkyBox\s*\(") or
     body_of(strip(read("engine/h2shared/gl_warp.c")), r"void R_DrawSkyBox\s*\("),
     "R_TextEff_BindWorldClass (0);", "R_DrawSkyBox")
uni = strip(read("engine/h2shared/gl_uniforms.c"))
wf = body_of(uni, r"void R_SetWorldFrag\s*\(")
need(wf, "memcpy (w.shiny, worldsurf_shiny, sizeof(w.shiny));", "R_SetWorldFrag")
need(wf, "memcpy (w.rusty, worldsurf_rusty, sizeof(w.rusty));", "R_SetWorldFrag")
need(body_of(uni, r"void R_SetAliasCausticsU\s*\("), "R_TextEff_BindAliasChrome ();", "R_SetAliasCausticsU")
bwc = body_of(GL_TEXTEFF, r"void R_TextEff_BindWorldClass\s*\(")
need(bwc, "R_SetWorldShiny (shiny, rusty); R_FlushUniforms (); }", "R_TextEff_BindWorldClass")
need(bwc, "R_BindTextureSlot (TEXEFF_SHINY_TMU, env ? env : gl_solid_white_texture);", "R_TextEff_BindWorldClass")
need(bwc, "R_BindTextureSlot (TEXEFF_RUSTY_TMU, overlay ? overlay : gl_solid_white_texture);",
     "R_TextEff_BindWorldClass")
need(body_of(GL_TEXTEFF, r"void R_TextEff_SetupFrame\s*\("), "R_TextEff_BindWorldClass (TEXEFF_SURF_NONE);",
     "R_TextEff_SetupFrame")
app = body_of(GL_TEXTEFF, r"void R_TextEff_Apply\s*\(")
need(app, "texeff_loaded = 0;", "R_TextEff_Apply")
need(app, "R_TextEff_ClearAliasChrome ();", "R_TextEff_Apply")
need(app, "for (i = 0; i < TEXEFF_MAP_COUNT; i++)", "R_TextEff_Apply")
need(app, 'q_snprintf (name, sizeof(name), TEXTEFF_DIR "%s", TextEff_MapName (i));', "R_TextEff_Apply")

dam = body_of(rmain, r"static void R_DrawAliasModel\s*\(")
if dam:
    i_set = dam.find("R_TextEff_SetAliasChrome (e);")
    i_frame = dam.find("R_SetupAliasFrame (e, paliashdr")
    i_fbclr = dam.find("R_TextEff_ClearAliasChrome ();")
    i_fb = dam.find("model_fullbright_pass = true;")
    i_restore = dam.rfind("R_TextEff_ClearAliasChrome ();")
    if not (0 <= i_set < i_frame):
        errors.append("R_DrawAliasModel: R_TextEff_SetAliasChrome must come before the base pass")
    if not (0 <= i_fbclr < i_fb):
        errors.append("R_DrawAliasModel: the chrome must be cleared before the fullbright re-draw")
    if not (i_restore > i_fb):
        errors.append("R_DrawAliasModel: the chrome must be cleared again on the way out")
else:
    errors.append("R_DrawAliasModel: not found")
need(body_of(rmain, r"static qboolean R_CollectAliasInstance\s*\("),
     "if (R_TextEff_ChromeWanted (clmodel)) return false;", "R_CollectAliasInstance")
# the first definition is the storage-buffer arm; the ES stub follows it
skel = body_of(rmain, r"static void GL_DrawAliasSkeletal\s*\(")
if skel:
    i_eye = skel.find("R_TextEff_SetChromeEye (eye);")
    i_caus = skel.find("R_SetAliasCausticsU (")
    if not (0 <= i_eye < i_caus):
        errors.append("GL_DrawAliasSkeletal: the chrome eye must be set before R_SetAliasCausticsU writes it")
else:
    errors.append("GL_DrawAliasSkeletal (the storage-buffer arm): not found")
for fn in (r"static void GL_DrawAliasFrame\s*\(", r"static void GL_DrawAliasFrameMD3\s*\("):
    b = body_of(rmain, fn)
    need(b, "if (do_chrome) GL_ImmLMCoord2f(tmp_chrome[idx][0], tmp_chrome[idx][1]);", fn)
    need(b, "GL_AliasChromeUV (&chrome, tmp_pos[vi], n, tmp_chrome[vi]);", fn)
need(body_of(rmain, r"static qboolean GL_AliasChromeSetup\s*\("),
     "if (!R_TextEff_AliasChrome (&c->scale, c->drift)) return false;", "GL_AliasChromeSetup")
need(body_of(rmain, r"static void GL_DrawAliasFrameMD3\s*\("),
     "do_chrome = GL_AliasChromeSetup (", "GL_DrawAliasFrameMD3")
need(body_of(rmain, r"static void GL_DrawAliasFrame\s*\("),
     "qboolean do_chrome = GL_AliasChromeSetup (", "GL_DrawAliasFrame")
need(body_of(strip(read("engine/h2shared/gl_model.c")), r"static void Mod_LoadTextures\s*\("),
     "loadmodel->textures[i]->texeff_class = TextEff_AnimSurfaceClass (loadmodel->textures[i]->name);",
     "Mod_LoadTextures")

# the vertex stages feed the varyings the fragment stages read
for f, line in (("salias_vert", "v_chromeuv = a_lmcoord;"),
                ("salias_inst_vert", "v_chromeuv = vec2(0.0);"),
                ("sskeletal_vert", "v_chromeuv = ChromeUV(u_chrome_eye, skinned_pos, skinned_normal, "
                                   "u_chrome_scale, u_chrome_drift);"),
                ("sworld_vert", "v_localview = -(transpose(mat3(u_modelview)) * u_modelview[3].xyz) - a_position;")):
    need(strip(read(f"engine/shaders/{f}.glsl")), line, f)
for f in ("salias_vert", "salias_inst_vert", "sskeletal_vert"):
    if not re.search(r"VERT_OUT\(7\) out highp vec2 v_chromeuv;", read(f"engine/shaders/{f}.glsl")):
        errors.append(f"{f}: v_chromeuv must be VERT_OUT(7), salias_frag's FRAG_IN(7)")
if not re.search(r"VERT_IN\(2\) in vec2 a_lmcoord;", read("engine/shaders/salias_vert.glsl")):
    errors.append("salias_vert: the immediate path streams the chrome uv as ATTR_LMCOORD (2)")

if errors:
    for e in errors:
        print("FAIL:", e)
    sys.exit(1)
print(f"PASS texteff chrome: uv maths pinned C/GLSL, off-gates in 3 stages, sampler budget "
      f"(world OIT {rows.get('sworld_oit.frag')}/16), units 16/17, {len(EXE)} jsHexen2 cvar names, wiring (#809)")
