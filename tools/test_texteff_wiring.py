#!/usr/bin/env python3
"""jsHexen2 TextEff/ effect maps are wired where they have to be (#808).

The logic (frame names, sequences, the blood screen's timing) is gate-tested
in C by engine/tests/texteff_test.c and the img_load search by imgcheck.  What
a C test cannot see is the wiring across files, and every piece of it fails
silently at run time.  This checks:

  * cvar names: each jsHexen2 spelling is a Cvar_RegisterAlias of the
    Hexenwail cvar it means, after that cvar is registered, and nothing sets a
    callback on a target after its alias (Cvar_RegisterAlias captures the
    target's callback at registration; a later Cvar_SetCallback replaces the
    forwarding and the jsHexen2 name stops following the Hexenwail one).  The
    GL client's aliases fit MAX_CVAR_ALIASES in cvar.c and in cvar.rs;
  * defaults: textured caustics on, the three look-changing effects off;
  * texture lifetime: R_TextEff_Apply runs after every static rebuild and
    purge -- right after each Draw_ApplyExternalFonts call that follows one
    (Draw_ReInit, VID_ChangeVideoMode, D_FlushCaches), and at startup once
    gl_texlevel is counted -- and never inside the static set (Draw_Init,
    before a Draw_CheckStaticSet).  An image loaded inside the set shifts the
    statics after it past gl_texlevel; one not reloaded after a purge keeps a
    dead GL name the driver recycles to the next map's textures;
  * units: every R_Shadow_InitProgram call in gl_shader.c (the three program
    builders) is followed by R_TextEff_InitProgram; R_SetWorldFrag and
    R_SetAliasCausticsU, which every world and alias path calls before its
    flush, call R_TextEff_BindUnits; the two units are 10 and 11 and no other
    code binds a literal 10 or 11;
  * shaders: u_caustictex in both world stages and the alias stage, u_detailtex
    in both world stages, each the same FRAG_TEX slot in the world pair;
    FragParams' u_ftexeff mirrored by r_fragparams_t.texeff at 144.

  test_texteff_wiring.py [--root DIR]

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


def cvar_decls(text):
    """C and Rust identifiers -> (cvar name, default)."""
    return {m.group(1): (m.group(2), m.group(3)) for pattern in (
        r'cvar_t\s+(\w+)\s*=\s*\{\s*"([^"]+)"\s*,\s*"([^"]*)"',
        r'static mut (\w+): CvarC\s*=\s*CvarC::new\(\s*c"([^"]+)"\s*,\s*c"([^"]*)"',
    ) for m in re.finditer(pattern, text)}


def registrations(path):
    # Normalize Rust raw borrows and optional trailing commas for the same
    # registration order, callback and alias-count checks as C.
    text = strip(read(path))
    if path.endswith(".rs"):
        text = re.sub(r"&raw mut\s+", "&", text)
        text = re.sub(r",\s*\)", ")", text)
    return text


GL_TEXTEFF = "engine/h2shared/gl_texteff.c"
VIEW = "engine/rust/src/cl_view.rs"

# ---------------------------------------------------------------- cvar names
EXPECT = {
    "gl_caustictexture": "r_caustics_texture",
    "gl_causticalpha": "r_caustics_intensity",
    "gl_detailtexture": "r_detail",
    "gl_detailscale": "r_detail_scale",
    "gl_detailalpha": "r_detail_alpha",
    "gl_water_reflection": "r_water_reflection",
    "crosshairtype": "crosshair_image",
    "crosshairsize": "crosshair_image_pixels",
    "crosshairalpha": "crosshair_image_alpha",
    "bloodscr": "r_bloodscreen",
    "bloodscrtime": "r_bloodscreen_time",
    "bloodscralpha": "r_bloodscreen_alpha",
    # #809's scalar spellings; its array-registered ones (the per-group
    # alphas and scales) are test_texteff_chrome.py's
    "gl_shinytexture": "r_shiny",
    "gl_shinynormalize": "r_shiny_normalize",
    "gl_shinydistancefactor": "r_shiny_distance",
    "gl_rustytexture": "r_rusty",
    "gl_alias_chrome": "r_chrome",
}
DEFAULTS = {
    "r_caustics_texture": "1",   # same feature, the pack's art
    "r_detail": "0",             # the other three change the look
    "crosshair_image": "-1",
    "r_bloodscreen": "0",
}

decls = {}
for f in (GL_TEXTEFF, VIEW, "engine/hexen2/gl_rmain.c"):
    decls.update(cvar_decls(strip(read(f))))

found = {}
for f in (GL_TEXTEFF, VIEW):
    s = registrations(f)
    for m in re.finditer(r"Cvar_RegisterAlias\s*\(\s*&(\w+)\s*,\s*&(\w+)\s*\)", s):
        a, t = m.group(1), m.group(2)
        if a not in decls or t not in decls:
            errors.append(f"{f}: alias {a} -> {t}: no cvar_t declaration for one of them")
            continue
        found[decls[a][0]] = decls[t][0]
        # registered before aliased: in the same file, or (r_caustics_intensity)
        # before R_TextEff_Init in R_Init
        reg = re.search(r"Cvar_RegisterVariable\s*\(\s*&%s\s*\)" % t, s)
        if reg and reg.start() > m.start():
            errors.append(f"{f}: {decls[t][0]} is aliased before it is registered")
        if not reg:
            rmisc = strip(read("engine/hexen2/gl_rmisc.c"))
            r1 = re.search(r"Cvar_RegisterVariable\s*\(\s*&%s\s*\)" % t, rmisc)
            r2 = re.search(r"R_TextEff_Init\s*\(\s*\)", rmisc)
            if not (r1 and r2 and r1.start() < r2.start()):
                errors.append(f"gl_rmisc.c: {decls[t][0]} must be registered before R_TextEff_Init aliases it")
        cb = [c for c in re.finditer(r"Cvar_SetCallback\s*\(\s*&%s\s*," % t, s) if c.start() > m.start()]
        if cb:
            errors.append(f"{f}: Cvar_SetCallback on {decls[t][0]} after its alias replaces the forwarding")
        if decls[a][1] != decls[t][1]:
            errors.append(f"{f}: alias {decls[a][0]} initializer '{decls[a][1]}' differs from "
                          f"{decls[t][0]}'s default '{decls[t][1]}'")
for js, hw in EXPECT.items():
    if found.get(js) != hw:
        errors.append(f"jsHexen2 cvar {js} must alias {hw}, found {found.get(js)}")
for js in found:
    if js not in EXPECT:
        errors.append(f"unexpected alias {js} -> {found[js]}")
for name, want in DEFAULTS.items():
    got = [d for (n, d) in decls.values() if n == name]
    if got != [want]:
        errors.append(f"{name} default must be {want}, found {got}")

# every alias the GL client registers, against both copies of the limit
# (an alias registered from an array in a loop, #809's, counts its array's
# length: the call is one line, the table entries are many)
total = 0
for f in ("engine/h2shared/gl_screen.c", "engine/h2shared/gl_vidsdl.c", GL_TEXTEFF, VIEW):
    t = registrations(f)
    arrays = {m.group(1): len(re.findall(r'\{\s*"', m.group(2))) for m in
              re.finditer(r"cvar_t\s+(\w+)\s*\[[^\]]*\]\s*=\s*\{(.*?)\n\};", t, re.S)}
    for m in re.finditer(r"Cvar_RegisterAlias\s*\(\s*&(\w+)(\s*\[)?", t):
        total += arrays.get(m.group(1), 1) if m.group(2) else 1
lim_c = re.search(r"#define\s+MAX_CVAR_ALIASES\s+(\d+)", read("engine/h2shared/cvar.c"))
lim_rs = re.search(r"const MAX_CVAR_ALIASES: c_int = (\d+);", read("engine/rust/src/cvar.rs"))
for name, lim in (("cvar.c", lim_c), ("cvar.rs", lim_rs)):
    if not lim:
        errors.append(f"{name}: MAX_CVAR_ALIASES not found")
    elif total > int(lim.group(1)):
        errors.append(f"{total} cvar aliases exceed {name}'s MAX_CVAR_ALIASES {lim.group(1)}")

# ---------------------------------------------------------- texture lifetime
APPLY = r"R_TextEff_Apply\s*\(\s*\)"
FONTS = r"Draw_ApplyExternalFonts\s*\(\s*\)\s*;"
SITES = {
    "engine/h2shared/gl_draw.c": r"void\s+Draw_ReInit\s*\(\s*void\s*\)",
    "engine/h2shared/gl_vidsdl.c": r"\bVID_ChangeVideoMode\s*\([^;{]*\)\s*\n?",
    "engine/hexen2/gl_rmisc.c": r"void\s+D_FlushCaches\s*\(\s*void\s*\)",
}
for f, sig in SITES.items():
    body = body_of(strip(read(f)), sig)
    if body is None:
        errors.append(f"{f}: cannot find {sig}")
        continue
    fonts = list(re.finditer(FONTS, body))
    apply = list(re.finditer(APPLY, body))
    if not fonts:
        errors.append(f"{f}: no Draw_ApplyExternalFonts in the rebuild/purge path")
        continue
    if len(apply) != 1:
        errors.append(f"{f}: R_TextEff_Apply must be called once in the rebuild/purge path, found {len(apply)}")
        continue
    between = body[fonts[-1].end():apply[0].start()]
    if apply[0].start() < fonts[-1].end() or re.search(r"\w+\s*\(", between):
        errors.append(f"{f}: R_TextEff_Apply must come straight after the last Draw_ApplyExternalFonts")
    chk = list(re.finditer(r"Draw_CheckStaticSet\s*\(", body))
    if chk and apply[0].start() < chk[-1].start():
        errors.append(f"{f}: R_TextEff_Apply runs before Draw_CheckStaticSet, inside the static set")
    if "D_FlushCaches" in sig:
        purge = re.search(r"D_ClearOpenGLTextures\s*\(\s*gl_texlevel\s*\)", body)
        if not purge or purge.start() > apply[0].start():
            errors.append(f"{f}: R_TextEff_Apply must follow the purge in D_FlushCaches")

host = body_of(strip(read("engine/rust/src/host_boot.rs")), r"unsafe fn start_client\([^)]*\)")
lvl = re.search(r"gl_texlevel\s*=\s*numgltextures\s*;", host)
app = re.search(APPLY, host)
script = re.search(r"Cmd_StartupScript\s*\(", host)
if not (lvl and app and script and lvl.end() <= app.start() < script.start()):
    errors.append("host_boot.rs: R_TextEff_Apply must run once gl_texlevel is counted and before the startup script")

for f in ("engine/h2shared/gl_draw.c",):
    di = body_of(strip(read(f)), r"void\s+Draw_Init\s*\(\s*void\s*\)")
    if di is None or re.search(APPLY, di):
        errors.append(f"{f}: Draw_Init must not load TextEff images (they would sit inside the static set)")

# --------------------------------------------------------------------- units
hdr = read("engine/h2shared/gl_texteff.h")
units = {m.group(1): int(m.group(2)) for m in
         re.finditer(r"#define\s+(TEXEFF_\w+_TMU)\s+(\d+)", hdr)}
# (#809's shine and overlay units, 16 and 17, are test_texteff_chrome.py's)
if {k: v for k, v in units.items() if k in ("TEXEFF_CAUSTIC_TMU", "TEXEFF_DETAIL_TMU")} != \
        {"TEXEFF_CAUSTIC_TMU": 10, "TEXEFF_DETAIL_TMU": 11}:
    errors.append(f"gl_texteff.h: units {units}, want caustic 10 and detail 11")
for p in (ROOT / "engine").rglob("*.c"):
    s = strip(p.read_text(errors="replace"))
    for m in re.finditer(r"R_BindTexture(?:Slot|Target)\s*\(\s*(1[01])\s*,", s):
        errors.append(f"{p.relative_to(ROOT)}: binds literal unit {m.group(1)}, a TextEff unit")

shader = strip(read("engine/h2shared/gl_shader.c"))
shadow = [m.start() for m in re.finditer(r"R_Shadow_InitProgram\s*\(", shader)]
teff = [m.start() for m in re.finditer(r"R_TextEff_InitProgram\s*\(", shader)]
if len(shadow) != 3 or len(teff) != 3:
    errors.append(f"gl_shader.c: {len(shadow)} R_Shadow_InitProgram and {len(teff)} "
                  "R_TextEff_InitProgram calls, want 3 and 3 (one per program builder)")
else:
    for a, b in zip(shadow, teff):
        if not (a < b and "R_UseProgram (0)" not in shader[a:b].replace("R_UseProgram(0)", "R_UseProgram (0)")):
            errors.append("gl_shader.c: R_TextEff_InitProgram must follow each R_Shadow_InitProgram "
                          "with the program still in use")

uni = strip(read("engine/h2shared/gl_uniforms.c"))
for fn in (r"void\s+R_SetWorldFrag\s*\(", r"void\s+R_SetAliasCausticsU\s*\("):
    b = body_of(uni, fn + r"[^)]*\)")
    if b is None or not re.search(r"R_TextEff_BindUnits\s*\(\s*\)", b):
        errors.append(f"gl_uniforms.c: {fn} must call R_TextEff_BindUnits")
setup = body_of(strip(read("engine/hexen2/gl_rmain.c")), r"static\s+void\s+R_SetupWorldFrame\s*\(\s*void\s*\)")
if setup is None or not re.search(r"R_TextEff_SetupFrame\s*\(", setup):
    errors.append("gl_rmain.c: R_SetupWorldFrame must call R_TextEff_SetupFrame")

# ------------------------------------------------------------------- shaders
def frag_tex(path, name):
    m = re.search(r"FRAG_TEX\((\d+)\)\s+uniform\s+sampler2D\s+%s\s*;" % name, strip(read(path)))
    return int(m.group(1)) if m else None


W, WO, A = ("engine/shaders/sworld_frag.glsl", "engine/shaders/sworld_opaque_frag.glsl",
            "engine/shaders/salias_frag.glsl")
for path in (W, WO, A):
    if frag_tex(path, "u_caustictex") is None:
        errors.append(f"{path}: no u_caustictex sampler")
for path in (W, WO):
    if frag_tex(path, "u_detailtex") is None:
        errors.append(f"{path}: no u_detailtex sampler")
if frag_tex(W, "u_caustictex") != frag_tex(WO, "u_caustictex") or \
   frag_tex(W, "u_detailtex") != frag_tex(WO, "u_detailtex"):
    errors.append("sworld_frag / sworld_opaque_frag: the TextEff samplers must share slots")

# The procedural caustics stay bit-identical to master's, so a player without
# the pack sees exactly what master drew: the value computed as
# `c = Caustics(v_worldxy, <time>);` and applied in master's evaluation order,
# (rgb * c) * intensity.  `rgb * (c * intensity)` rounds differently in about
# a third of float32 inputs, and the two world twins must not differ.  The
# textured arm is the only other one: a modulate around the frame mean.
PROC = {W: "u_caustics", WO: "u_caustics", A: "u_alias_caustics"}
for path, u in PROC.items():
    code = re.sub(r"\s+", " ", strip(read(path)))
    if not re.search(r"\bc = Caustics\(v_worldxy, %s\.y\);" % u, code):
        errors.append(f"{path}: the procedural value must be `c = Caustics(v_worldxy, {u}.y);`")
    apply = re.findall(r"color\.rgb \+= color\.rgb \* [^;]*;", code)
    want = f"color.rgb += color.rgb * c * {u}.x;"
    if apply != [want]:
        errors.append(f"{path}: the procedural caustics must be applied exactly as master, `{want}` "
                      f"(found {apply})")
    if len(re.findall(r"color\.rgb \*= CausticsModulate\(", code)) != 1:
        errors.append(f"{path}: the TextEff caustics must be one CausticsModulate")
    if not re.search(r"if \(u_caustics_tex\.x > 0\.0\) (?:\{ )?color\.rgb \*= CausticsModulate\([^;]*; "
                     r"(?:\} )?else (?:\{ )?(?:float c = Caustics\([^;]*; )?" + re.escape(want), code):
        errors.append(f"{path}: the textured and procedural arms must be one if/else on u_caustics_tex.x")
inc = strip(read("engine/shaders/caustics.inc"))
mod = body_of(inc, r"vec3\s+CausticsModulate\s*\([^)]*\)")
if mod is None or not re.search(r"vec3\(1\.0\) \+ \(texel - vec3\(0\.5\)\)", mod):
    errors.append("caustics.inc: CausticsModulate must modulate around 0.5, the re-centred mean")
gl = strip(read(GL_TEXTEFF))
lc = body_of(gl, r"static\s+int\s+R_TextEff_LoadCaustics\s*\(\s*void\s*\)")
if lc is None or not re.search(r"TextEff_MeanLuma\s*\(", lc) or \
        not re.search(r"TextEff_CenterOnMean\s*\([^;]*\);\s*tex\s*=\s*GL_LoadTexture", lc):
    errors.append("gl_texteff.c: the caustic frames must be re-centred on the set's mean before upload")
ap = body_of(gl, r"void\s+R_TextEff_Apply\s*\(\s*void\s*\)")
if ap is None or not re.search(r"R_SetCausticsTexture\s*\(\s*0\.0f", ap) or \
        not re.search(r"R_SetWorldDetail\s*\(\s*0\.0f", ap):
    errors.append("gl_texteff.c: R_TextEff_Apply must clear the uniform side's caustic and detail state")
# NaN-proof cvar reads: every float cvar the draws read goes through the clamp
for cv in ("r_detail_alpha", "r_detail_scale", "crosshair_image_size", "crosshair_image_pixels",
           "crosshair_image_alpha", "r_bloodscreen_alpha"):
    if not re.search(r"R_TextEff_Clamp\s*\(\s*%s\.value" % cv, gl):
        errors.append(f"gl_texteff.c: {cv} must be read through R_TextEff_Clamp (NaN-safe)")
clp = body_of(gl, r"static\s+float\s+R_TextEff_Clamp\s*\([^)]*\)")
if clp is None or "!(v == v)" not in clp:
    errors.append("gl_texteff.c: R_TextEff_Clamp must reject NaN")
# the blood pick must not draw from libc's stream, which gamecode shares
pd = body_of(strip(read("engine/rust/src/cl_view.rs")), r"fn\s+V_ParseDamage\s*\(\s*\)")
if pd is None or re.search(r"\brand\s*\(", pd) or not re.search(r"TextEff_Rand\s*\(", pd):
    errors.append("cl_view.rs: V_ParseDamage must pick the blood image with TextEff_Rand, never rand ()")
if not re.search(r"highp\s+vec4\s+u_ftexeff\s*;\s*/\*\s*144", read("engine/shaders/uniforms.inc")):
    errors.append("uniforms.inc: FragParams must carry u_ftexeff at 144")
if not re.search(r"float\s+texeff\[4\]\s*;\s*/\*\s*144", read("engine/h2shared/gl_uniforms.h")):
    errors.append("gl_uniforms.h: r_fragparams_t must carry texeff[4] at 144")

if errors:
    for e in errors:
        print("FAIL:", e)
    sys.exit(1)
print(f"PASS texteff wiring: {len(EXPECT)} jsHexen2 cvar names, {total} aliases in the GL client, "
      f"{len(SITES) + 1} reload sites, {len(teff)} program builders, units {sorted(units.values())} (#808)")
