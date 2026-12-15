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
ap.add_argument("--print-off-pins", metavar="SHADER_DIR",
                help="print stage_digest pins for the stages in SHADER_DIR (master's) and exit")
ARGS = ap.parse_args()
ROOT = Path(ARGS.root)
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


def squash_keep(t):
    """Whitespace runs to one space."""
    return " ".join(t.split())


def need(text, what, where):
    """`what` must appear in `text`, whitespace aside."""
    if text is None:
        errors.append(f"{where}: not found")
        return False
    if squash(what) not in squash(text):
        errors.append(f"{where}: missing `{what}`")
        return False
    return True



def gate_of(code, pos):
    """The condition that lexically guards the statement at `pos` in a
    function body: the `if (...)` right before it when the `if` has no
    braces, else the `if (...)` that opens the innermost `{` around it.
    None when that innermost block is the function's own."""
    # the statement's start: just after the previous ; { or }
    st = max(code.rfind(c, 0, pos) for c in ";{}") + 1
    head = re.sub(r"(?m)^\s*#.*$", "", code[st:pos])   # preprocessor lines are not code
    # `if (cond) stmt` with no braces, the statement possibly an assignment
    # whose right-hand side holds `pos`
    m = re.match(r"\s*if\s*\((.*)\)\s*(?:[\w.\[\]]+\s*[-+*/]?=\s*)?$", head, re.S)
    if m:
        return " ".join(m.group(1).split())
    depth = 0
    for i in range(pos - 1, -1, -1):
        c = code[i]
        if c == "}":
            depth += 1
        elif c == "{":
            if depth == 0:
                b = max(code.rfind(ch, 0, i) for ch in ";{}") + 1
                m = re.search(r"\bif\s*\((.*)\)\s*$", re.sub(r"(?m)^\s*#.*$", "", code[b:i]), re.S)
                return " ".join(m.group(1).split()) if m else None
            depth -= 1
    return None


# every statement #809 added, and the condition that must guard it: a read or
# a write outside its branch would run (and, for a write, change the frame)
# with the effect off.  Any of these moved out of its branch fails here.
GATED = {
    "world": [(r"texture\s*\(\s*u_shinytex", "u_shiny.x > 0.0 && u_lightdebug.y < 0.5"),
              (r"\bShinyUV\s*\(", "u_shiny.x > 0.0 && u_lightdebug.y < 0.5"),
              (r"dFdx\s*\(\s*v_localview", "u_shiny.x > 0.0 && u_lightdebug.y < 0.5"),
              (r"texture\s*\(\s*u_rustytex", "u_rusty > 0.0 && u_lightdebug.y < 0.5"),
              (r"tex\.rgb\s*=\s*mix\s*\(\s*tex\.rgb\s*,\s*rust", "u_rusty > 0.0 && u_lightdebug.y < 0.5"),
              (r"color\.rgb\s*\*=\s*shine", "u_shiny.x > 0.0")],
    "alias": [(r"texture\s*\(\s*u_chrometex", "u_alias_chrome > 0.0"),
              (r"color\.rgb\s*\*=\s*chrome", "u_alias_chrome > 0.0")],
}


def check_gated(name, code, kind):
    for rx, want in GATED[kind]:
        hits = list(re.finditer(rx, code))
        if not hits:
            errors.append(f"{name}: no `{rx}` to check")
        for h in hits:
            g = gate_of(code, h.start())
            if g != want:
                errors.append(f"{name}: `{code[h.start():h.start() + 30].strip()}` is guarded by "
                              f"{g!r}, not `if ({want})`")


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

# The same expressions, numerically: texteff.inc's two functions run through
# a small evaluator for the GLSL they are written in (vec2/vec3 with swizzles,
# dot, normalize, abs, roundEven -- Python's round() is half-to-even too), and
# texteff.c's, compiled with cc, at the same fixed inputs.  Text pins above
# catch an edit to one side; this catches two edits that agree in shape but
# not in value.
class V:
    def __init__(self, *c):
        self.c = [float(x) for x in c]

    def __getattr__(self, name):
        idx = ["xyzw".index(ch) for ch in name]
        return self.c[idx[0]] if len(idx) == 1 else V(*[self.c[i] for i in idx])

    def _op(self, o, f):
        oc = o.c if isinstance(o, V) else [o] * len(self.c)
        return V(*[f(a, b) for a, b in zip(self.c, oc)])

    __add__ = lambda s, o: s._op(o, lambda a, b: a + b)
    __sub__ = lambda s, o: s._op(o, lambda a, b: a - b)
    __mul__ = lambda s, o: s._op(o, lambda a, b: a * b)
    __rmul__ = __mul__
    __neg__ = lambda s: V(*[-a for a in s.c])
    __rsub__ = lambda s, o: V(*[o - a for a in s.c])
    __radd__ = __add__


def _len(v):
    return sum(a * a for a in v.c) ** 0.5


GLSL_ENV = {"vec2": V, "vec3": V, "dot": lambda a, b: sum(x * y for x, y in zip(a.c, b.c)),
            "normalize": lambda v: V(*[a / _len(v) for a in v.c]),
            "abs": lambda v: V(*[abs(a) for a in v.c]) if isinstance(v, V) else abs(v),
            "roundEven": lambda v: V(*[float(round(a)) for a in v.c])}


def glsl_fn(src, name):
    m = re.search(r"\bhighp\s+vec2\s+%s\s*\(([^)]*)\)\s*\{" % name, src)
    if not m:
        return None
    params = [p.split()[-1] for p in m.group(1).split(",")]
    body = body_of(src, r"\bhighp\s+vec2\s+%s\s*\(" % name)[1:-1]
    lines = []
    for stmt in [x.strip() for x in body.split(";") if x.strip()]:
        stmt = " ".join(stmt.split())
        stmt = re.sub(r"^(?:highp\s+)?(?:vec2|vec3|float)\s+", "", stmt)
        mm = re.match(r"if \((.*?)\) (.*)$", stmt)
        if mm:
            lines.append(f"    if {mm.group(1)}: {mm.group(2)}")
        else:
            lines.append("    " + stmt)
    code = f"def {name}({', '.join(params)}):\n" + "\n".join(lines) + "\n"
    ns = dict(GLSL_ENV)
    exec(code, ns)
    return ns[name]


def check_uv_numbers():
    import shutil
    import subprocess
    import tempfile
    cc = shutil.which("cc") or shutil.which("gcc")
    shiny, chrome = glsl_fn(INC, "ShinyUV"), glsl_fn(INC, "ChromeUV")
    if not shiny or not chrome:
        errors.append("texteff.inc: cannot evaluate ShinyUV / ChromeUV")
        return
    cases_s = [((1, 0, 1), (0, 0, 1), 0.5, 1, 2.0), ((3, -2, 5), (1, 0, 0), 0.25, 0, 6.0),
               ((-4, 7, 1), (0.6, 0.8, 0), 1.0, 1, 1.0), ((0, 1, 0), (0.5, 0.5, 0.70710678), 0.5, 0, 8.0),
               ((2, 2, -9), (0, -1, 0), 0.75, 1, 4.0)]
    cases_c = [((100, 0, 0), (0, 0, 0), (1, 0, 0), 2.0, (0, 0)), ((5, -8, 20), (1, 2, 3), (0, 0, 1), 0.2, (0.3, 0.9)),
               ((-30, 12, 4), (2, -1, 0), (0.267261, 0.534522, 0.801784), 8.0, (0.5, 1.0))]
    drv = ["#include <stdio.h>", '#include "texteff.h"', "int main (void) { float o[2];"]
    for v, n, f, nz, sc in cases_s:
        drv.append("{ const float v[3] = {%r,%r,%r}, n[3] = {%r,%r,%r}; TextEff_ShinyUV (v, n, %rf, %d, %rf, o);"
                   ' printf ("%%.6f %%.6f\\n", o[0], o[1]); }' % (*map(float, v), *map(float, n), f, nz, sc))
    for e, p, n, sc, d in cases_c:
        drv.append("{ const float e[3] = {%r,%r,%r}, p[3] = {%r,%r,%r}, n[3] = {%r,%r,%r}, d[2] = {%r,%r};"
                   ' TextEff_ChromeUV (e, p, n, %rf, d, o); printf ("%%.6f %%.6f\\n", o[0], o[1]); }'
                   % (*map(float, e), *map(float, p), *map(float, n), *map(float, d), sc))
    drv.append("return 0; }")
    if not cc:
        errors.append("no cc: cannot run texteff.c's uv functions against texteff.inc's")
        return
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        (t / "d.c").write_text("\n".join(drv) + "\n")
        r = subprocess.run([cc, "-O0", f"-I{ROOT}/engine/h2shared", "-o", str(t / "d"), str(t / "d.c"),
                            str(ROOT / "engine/h2shared/texteff.c"), "-lm"], capture_output=True, text=True)
        if r.returncode:
            errors.append("cannot build the uv driver: " + r.stderr.strip()[-200:])
            return
        got = [tuple(map(float, l.split())) for l in
               subprocess.run([str(t / "d")], capture_output=True, text=True).stdout.split("\n") if l.strip()]
    want = [shiny(V(*v), V(*n), V(sc, f, float(nz))) for v, n, f, nz, sc in cases_s]
    want += [chrome(V(*e), V(*p), V(*n), sc, V(*d)) for e, p, n, sc, d in cases_c]
    for i, (g, w) in enumerate(zip(got, want)):
        if any(abs(a - b) > 2e-4 for a, b in zip(g, w.c)):
            errors.append(f"uv case {i}: texteff.c gives {g}, texteff.inc {tuple(round(x, 6) for x in w.c)}")
    if len(got) != len(want):
        errors.append(f"uv driver printed {len(got)} results, want {len(want)}")


check_uv_numbers()

# ------------------------------------------------------------ off means off
WORLD = {"sworld_frag": strip(read("engine/shaders/sworld_frag.glsl")),
         "sworld_opaque_frag": strip(read("engine/shaders/sworld_opaque_frag.glsl"))}
for name, src in WORLD.items():
    main = body_of(src, r"void\s+main\s*\(\s*\)")
    if not main:
        errors.append(f"{name}: no main")
        continue
    # every new read and write is lexically inside its own gate
    check_gated(name, main, "world")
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
if amain:
    check_gated("salias_frag", amain, "alias")
if re.search(r"#ifndef OIT[^#]*u_chrometex", read("engine/shaders/salias_frag.glsl")):
    errors.append("salias_frag: the chrome must not be under #ifndef OIT: translucent models take it too")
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


# ------------------------------------------------- off is master's program
# Every #809 statement, varying, sampler and include is under #ifdef TEXEFF,
# and only the TEXEFF twins define it, so the programs the GPU runs while the
# effects are off are the stages as master (#812) had them.  Pinned: each
# affected stage, as each arm the engine and the offline builds compile it
# (desktop, ES, Vulkan, OIT, affine, affine OIT), preprocessed with its
# includes expanded and comments out, hashes to what master's sources gave.
# The one allowance is the uniform blocks' new trailing members (and their
# alias #defines): a block is one layout for every program that reads it, so
# the off programs declare them and read none.
OFF_ALLOWED = re.compile(r"\b(u_wfshiny|u_wfrusty|u_afchrome|u_avchrome|u_avchromed|u_shiny|u_rusty|"
                         r"u_alias_chrome|u_chrome_eye|u_chrome_scale|u_chrome_drift|u_chrome_on)\b")
OFF_ARMS = {"desk": (), "es": ("GL_ES",), "vk": ("VULKAN",), "oit": ("OIT",), "np": ("NOPERSP",),
            "np_oit": ("NOPERSP", "OIT")}
OFF_STAGES = {"sworld_vert": ("desk", "es", "vk"), "sworld_frag": ("desk", "es", "vk", "oit"),
              "sworld_opaque_frag": ("desk", "es", "vk"),
              "salias_vert": ("desk", "es", "vk", "np"),
              "salias_frag": ("desk", "es", "vk", "oit", "np", "np_oit"),
              "sskeletal_vert": ("desk", "vk", "np"), "salias_inst_vert": ("desk", "vk", "np")}
# master 4110ffa95's stages through stage_digest, frozen (regenerate with
# --print-off-pins <dir holding master's engine/shaders>)
OFF_PINS = {
    ("sworld_vert", "desk"): "2339c1ac32cbc530",
    ("sworld_vert", "es"): "2339c1ac32cbc530",
    ("sworld_vert", "vk"): "bb60a4e938c81f0d",
    ("sworld_frag", "desk"): "b5968e156f05c960",
    ("sworld_frag", "es"): "7f0a4f48d01abd23",
    ("sworld_frag", "vk"): "0010a7c24a6357d2",
    ("sworld_frag", "oit"): "451d8ba666f56ada",
    ("sworld_opaque_frag", "desk"): "56edcd5138ab3495",
    ("sworld_opaque_frag", "es"): "7ea117a3fa33c3e3",
    ("sworld_opaque_frag", "vk"): "f9d14c806e07eff4",
    ("salias_vert", "desk"): "6ac21817e6a646c7",
    ("salias_vert", "es"): "456e90b9ab536ce8",
    ("salias_vert", "vk"): "101c401be5b41bdc",
    ("salias_vert", "np"): "7dfd1b439ea6919b",
    ("salias_frag", "desk"): "2b6f854431c35030",
    ("salias_frag", "es"): "b11a59e7d708105d",
    ("salias_frag", "vk"): "a1cd9b96c9b642ee",
    ("salias_frag", "oit"): "d5784ab5201bedcc",
    ("salias_frag", "np"): "12cf8f89353b23ee",
    ("salias_frag", "np_oit"): "6e8d48d16bf5dd28",
    ("sskeletal_vert", "desk"): "264d5289b26872f7",
    ("sskeletal_vert", "vk"): "3920d2be766e7b92",
    ("sskeletal_vert", "np"): "64ca250fdccc1703",
    ("salias_inst_vert", "desk"): "955468813a027c36",
    ("salias_inst_vert", "vk"): "9407362f20d83130",
    ("salias_inst_vert", "np"): "e2b1090ba84f48ba",
}


def _expand(text, shdir):
    for _ in range(32):
        m = re.search(r'#include "([^"]+)"', text)
        if not m:
            break
        text = text.replace(f'#include "{m.group(1)}"\n', (shdir / m.group(1)).read_text())
    return text


def _preprocess(text, defined):
    out, stack, defs = [], [], set(defined)

    def live():
        return all(x[0] for x in stack)

    def ev(expr):
        e = re.sub(r"defined\s*\(\s*(\w+)\s*\)|defined\s+(\w+)",
                   lambda m: "1" if (m.group(1) or m.group(2)) in defs else "0", expr)
        e = re.sub(r"\b[A-Za-z_]\w*\b", "0", e)
        return bool(eval(e.replace("&&", " and ").replace("||", " or ").replace("!", " not ")))
    for line in text.split("\n"):
        m = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif|define|undef)\b\s*(.*)", line)
        if not m:
            if live():
                out.append(line)
            continue
        d, rest = m.group(1), m.group(2).strip()
        if d in ("ifdef", "ifndef"):
            v = (rest.split()[0] in defs) == (d == "ifdef")
            stack.append([v, v])
        elif d == "if":
            v = ev(rest)
            stack.append([v, v])
        elif d == "elif":
            v = not stack[-1][1] and ev(rest)
            stack[-1] = [v, stack[-1][1] or v]
        elif d == "else":
            stack[-1] = [not stack[-1][1], True]
        elif d == "endif":
            stack.pop()
        elif d == "define" and live():
            defs.add(rest.split("(")[0].split()[0])
            out.append(line)
        elif d == "undef" and live():
            defs.discard(rest.split()[0])
    return "\n".join(out)


def stage_digest(shdir, stage, arm):
    import hashlib
    t = strip(_preprocess(strip(_expand((shdir / f"{stage}.glsl").read_text(), shdir)), OFF_ARMS[arm]))
    lines = [" ".join(l.split()) for l in t.split("\n")]
    lines = [l for l in lines if l and not OFF_ALLOWED.search(l)]
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()[:16]


_pins_dir = ARGS.print_off_pins
if _pins_dir:
    for st, arms in OFF_STAGES.items():
        for arm in arms:
            print(f'    ("{st}", "{arm}"): "{stage_digest(Path(_pins_dir), st, arm)}",')
    sys.exit(0)
for st, arms in OFF_STAGES.items():
    for arm in arms:
        got = stage_digest(ROOT / "engine/shaders", st, arm)
        if got != OFF_PINS.get((st, arm)):
            errors.append(f"{st} ({arm}) without TEXEFF hashes to {got}, master's was {OFF_PINS.get((st, arm))}: "
                          "an effects-off program is no longer master's")
for st in ("sworld_vert", "sworld_frag", "sworld_opaque_frag", "salias_vert", "salias_frag", "sskeletal_vert"):
    if "#ifdef TEXEFF" not in read(f"engine/shaders/{st}.glsl"):
        errors.append(f"{st}: the #809 code must sit under #ifdef TEXEFF")

# ------------------------------------------------------------ sampler budget
for name, src in WORLD.items():
    raw = read(f"engine/shaders/{name}.glsl")
    m = re.search(r"#ifdef TEXEFF\s*\nFRAG_TEX\(11\) uniform sampler2D u_shinytex;\s*\n"
                  r"FRAG_TEX\(12\) uniform sampler2D u_rustytex;\s*\n#endif", raw)
    if not m or len(re.findall(r"uniform sampler2D u_(?:shiny|rusty)tex;", raw)) != 2:
        errors.append(f"{name}: u_shinytex / u_rustytex at 11 / 12, once each, under #ifdef TEXEFF "
                      "(after the 0..10 block; the OIT twin, at 15 of 16, never defines TEXEFF)")
    if not re.search(r"#ifdef TEXEFF\s*\n#define LIGHTGRID_SSBO_SLOT 14\b[^\n]*\n#else\s*\n"
                     r"#define LIGHTGRID_SSBO_SLOT 12\s*\n#endif", raw):
        errors.append(f"{name}: LIGHTGRID_SSBO_SLOT must be 14 under TEXEFF (13 samplers + u_lightgrid), 12 without")
araw = read("engine/shaders/salias_frag.glsl")
if not re.search(r"#ifdef TEXEFF\s*\nFRAG_TEX\(6\) uniform sampler2D u_chrometex;\s*\n#endif", araw):
    errors.append("salias_frag: u_chrometex must be FRAG_TEX(6), after the desktop block, under #ifdef TEXEFF")
for want in (r"FRAG_TEX\(5\) uniform highp samplerCubeArrayShadow u_dlshadowmap;", r"#define OIT_TEX0 6\b",
             r"#ifdef TEXEFF\s*\n#define LIGHTGRID_SSBO_SLOT 8\b[^\n]*\n#else\s*\n#define LIGHTGRID_SSBO_SLOT 7\s*\n#endif"):
    if not re.search(want, araw):
        errors.append(f"salias_frag: want `{want}` (master's numbering, plus the chrome sampler under TEXEFF)")
refl = read("engine/h2shared/gl_progid_refl.h")
rows = {m.group(1): int(m.group(2)) for m in
        re.finditer(r'\{\s*"([\w.]+\.frag)",\s*RPROG_REFL_FRAGMENT,\s*(\d+),', refl)}
# master's counts for the off programs, plus the effect twins'
for blob, want in (("sworld_oit.frag", 15), ("sworld.frag", 11), ("sworld_opaque.frag", 11),
                   ("salias.frag", 6), ("salias_oit.frag", 10), ("salias_np.frag", 6),
                   ("sworld_texeff.frag", 13), ("sworld_opaque_texeff.frag", 13), ("salias_texeff.frag", 7)):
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
# Zero cost when off: with both world switches off and nothing live, a bind
# returns before the lookup, the binds, the compare and the flush (under -gpu
# a repeated bind is not folded, so it would show in r_speeds); the alias
# flush likewise for an entity without chrome after one without.
if bwc and not re.match(r"\{[^;]*?;?\s*(?:\w[\w\s*,=\[\]{}.0-9f]*;\s*)*"
                        r"if \(!r_shiny\.integer && !r_rusty\.integer && !world_shine_live\)\s*return;",
                        squash_keep(bwc)):
    errors.append("R_TextEff_BindWorldClass must start (after its declarations) with "
                  "`if (!r_shiny.integer && !r_rusty.integer && !world_shine_live) return;`")
need(bwc, "world_shine_live = (env || overlay);", "R_TextEff_BindWorldClass")
bac = body_of(GL_TEXTEFF, r"void R_TextEff_BindAliasChrome\s*\(")
need(bac, "if (!on && !alias_chrome_live) return;", "R_TextEff_BindAliasChrome")
need(bac, "alias_chrome_live = on;", "R_TextEff_BindAliasChrome")
if bac and bac.find("if (!on && !alias_chrome_live)") > bac.find("R_BindTextureSlot"):
    errors.append("R_TextEff_BindAliasChrome: the off early-out must come before any bind or write")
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
    # jsHexen2's chrome pass runs on every model with chrome, translucent ones
    # included (0x4175c0 follows the translucent and opaque branches alike),
    # so the set is not behind any alpha / translucency test.  (The OIT pass
    # and r_softemu's affine twins draw without it: R_AliasProgram.)
    if gate_of(dam, i_set) != "r_texeff_live":
        errors.append("R_DrawAliasModel: R_TextEff_SetAliasChrome must run for every entity "
                      "(jsHexen2 chromes translucent models too)")
else:
    errors.append("R_DrawAliasModel: not found")
need(body_of(rmain, r"static qboolean R_CollectAliasInstance\s*\("),
     "if (r_texeff_live && R_TextEff_ChromeWanted (clmodel)) return false;", "R_CollectAliasInstance")
# the first definition is the storage-buffer arm; the ES stub follows it
skel = body_of(rmain, r"static void GL_DrawAliasSkeletal\s*\(")
if skel:
    i_eye = skel.find("R_TextEff_SetChromeEye (eye);")
    i_caus = skel.find("R_SetAliasCausticsU (")
    if not (0 <= i_eye < i_caus):
        errors.append("GL_DrawAliasSkeletal: the chrome eye must be set before R_SetAliasCausticsU writes it")
    need(skel, "if (R_TextEff_ModelEye (cmv, eye)) R_TextEff_SetChromeEye (eye); "
               "else R_TextEff_ClearAliasChrome ();", "GL_DrawAliasSkeletal (a singular modelview drops the chrome)")
else:
    errors.append("GL_DrawAliasSkeletal (the storage-buffer arm): not found")
for fn in (r"static void GL_DrawAliasFrame\s*\(", r"static void GL_DrawAliasFrameMD3\s*\("):
    b = body_of(rmain, fn)
    need(b, "if (do_chrome) GL_ImmLMCoord2f(tmp_chrome[idx][0], tmp_chrome[idx][1]);", fn)
    need(b, "GL_AliasChromeUV (&chrome, tmp_pos[vi], n, tmp_chrome[vi]);", fn)
need(body_of(rmain, r"static qboolean GL_AliasChromeSetup\s*\("),
     "if (!R_TextEff_AliasChrome (&c->scale, c->drift)) return false;", "GL_AliasChromeSetup")
need(body_of(rmain, r"static void GL_DrawAliasFrameMD3\s*\("),
     "do_chrome = r_texeff_live && GL_AliasChromeSetup (", "GL_DrawAliasFrameMD3")
need(body_of(rmain, r"static void GL_DrawAliasFrame\s*\("),
     "qboolean do_chrome = r_texeff_live && GL_AliasChromeSetup (", "GL_DrawAliasFrame")
need(body_of(strip(read("engine/h2shared/gl_model.c")), r"static void Mod_LoadTextures\s*\("),
     "loadmodel->textures[i]->texeff_class = TextEff_AnimSurfaceClass (loadmodel->textures[i]->name);",
     "Mod_LoadTextures")

# Every per-texture, per-entity and per-draw #809 call sits behind the one
# flag R_TextEff_SetupFrame computes, so with the effects off the frame makes
# none of them (review round 3, #815).
LIVE_SITES = {
    "engine/hexen2/gl_rsurf.c": [r"R_TextEff_BindWorldTexture\s*\(", r"R_TextEff_BindWorldClass\s*\("],
    "engine/hexen2/gl_rmain.c": [r"R_TextEff_BindWorldClass\s*\(", r"R_TextEff_SetAliasChrome\s*\(",
                                 r"GL_GetModelview\s*\(\s*cmv\s*\)"],
    "engine/h2shared/gl_worldcull.c": [r"R_TextEff_BindWorldTexture\s*\("],
    "engine/h2shared/gl_warp.c": [r"R_TextEff_BindWorldClass\s*\("],
    "engine/h2shared/gl_uniforms.c": [r"R_TextEff_BindAliasChrome\s*\(", r"memcpy\s*\(\s*w\.shiny"],
}
n_live = 0
for f, rxs in LIVE_SITES.items():
    code = strip(read(f))
    for rx in rxs:
        for m in re.finditer(rx, code):
            if re.match(r"\s*\w+\s+R_TextEff_\w+\s*\(", code[max(0, code.rfind("\n", 0, m.start())):m.end()]) \
                    and code[m.end():].lstrip().startswith(("const", "int", "void")):
                continue          # a declaration or definition, not a call
            n_live += 1
            g = gate_of(code, m.start())
            if g != "r_texeff_live":
                errors.append(f"{f}: `{code[m.start():m.start() + 40].strip()}` is guarded by {g!r}, "
                              "not `if (r_texeff_live)`")
dam_body = body_of(rmain, r"void R_DrawAliasModel\s*\(")
n_clear = 0
for m in re.finditer(r"R_TextEff_ClearAliasChrome\s*\(", dam_body):
    n_clear += 1
    n_live += 1
    if gate_of(dam_body, m.start()) != "r_texeff_live":
        errors.append("R_DrawAliasModel: a R_TextEff_ClearAliasChrome call is not behind `if (r_texeff_live)`")
if n_clear != 2:
    errors.append(f"R_DrawAliasModel: expected 2 R_TextEff_ClearAliasChrome calls (fullbright pass, restore), found {n_clear}")
for f, line in (("engine/hexen2/gl_rmain.c", "do_chrome = r_texeff_live && GL_AliasChromeSetup (md3_one, md3_zero, &chrome);"),
                ("engine/hexen2/gl_rmain.c", "qboolean do_chrome = r_texeff_live && GL_AliasChromeSetup (paliashdr->scale,"),
                ("engine/hexen2/gl_rmain.c", "if (r_texeff_live && R_TextEff_ChromeWanted (clmodel)) return false;")):
    need(strip(read(f)), line, f)
    n_live += 1
need(body_of(GL_TEXTEFF, r"void R_TextEff_SetupFrame\s*\("),
     "r_texeff_live = world || chrome || world_shine_live || alias_chrome_live;", "R_TextEff_SetupFrame")
if n_live < 14:
    errors.append(f"only {n_live} r_texeff_live-guarded call sites found; the scan is broken")

# the vertex stages feed the varyings the fragment stages read
for f, line in (("salias_vert", "v_chromeuv = a_lmcoord;"),
                ("sskeletal_vert", "v_chromeuv = vec2(0.0); if (u_chrome_on > 0.5) "
                                   "v_chromeuv = ChromeUV(u_chrome_eye, skinned_pos, skinned_normal, "
                                   "u_chrome_scale, u_chrome_drift);"),
                ("sworld_vert", "v_localview = -(transpose(mat3(u_modelview)) * u_modelview[3].xyz) - a_position;")):
    need(strip(read(f"engine/shaders/{f}.glsl")), line, f)
for f in ("salias_vert", "sskeletal_vert"):
    if not re.search(r"#ifdef TEXEFF\s*\nVERT_OUT\(7\) out highp vec2 v_chromeuv;", strip(read(f"engine/shaders/{f}.glsl")).replace(" \n", "\n").replace("\n\n", "\n")):
        errors.append(f"{f}: v_chromeuv must be VERT_OUT(7), salias_frag's FRAG_IN(7), under #ifdef TEXEFF")
if "v_chromeuv" in strip(read("engine/shaders/salias_inst_vert.glsl")):
    errors.append("salias_inst_vert: the instanced path never draws chrome and links the plain fragment stage; "
                  "it declares no v_chromeuv")

# the variant programs and their selection
gsh = strip(read("engine/h2shared/gl_shader.c"))
need(gsh, '#define GLSL_TEXEFF "#define TEXEFF 1\\n"', "gl_shader.c")
for row, (vs, fs, vb, fb) in {"RPROG_WORLD_TEXEFF": ("sworld_vert", "sworld_frag", "sworld_texeff.vert", "sworld_texeff.frag"),
                              "RPROG_WORLD_OPAQUE_TEXEFF": ("sworld_vert", "sworld_opaque_frag", "sworld_texeff.vert",
                                                            "sworld_opaque_texeff.frag"),
                              "RPROG_ALIAS_TEXEFF": ("salias_vert", "salias_frag", "salias_texeff.vert", "salias_texeff.frag"),
                              "RPROG_SKELETAL_TEXEFF": ("sskeletal_vert", "salias_frag", "sskeletal_texeff.vert",
                                                        "salias_texeff.frag")}.items():
    if not re.search(r"\[%s\] = \{ \"\w+\", RPROG_LINK_ATTRIBS, \{\s*\{ GLSL_VERT_HEADER GLSL_TEXEFF, %s, \"%s\" \},"
                     r"\s*\{ GLSL_(?:WORLD|ALIAS)_FRAG_HEADER GLSL_TEXEFF, %s, \"%s\" \} \} \}," % (row, vs, vb, fs, fb), gsh):
        errors.append(f"gl_shader.c: the {row} row must build {vb} + {fb} with GLSL_TEXEFF on both stages")
if len(re.findall(r"GLSL_TEXEFF", gsh)) != 9:
    errors.append("gl_shader.c: GLSL_TEXEFF belongs to the four TextEff rows only (8 uses and its #define)")
need(body_of(gsh, r"qboolean GL_SelectWorldTexEff\s*\("),
     "gl_shader_world = on ? gl_shader_world_texeff : gl_shader_world_base;", "GL_SelectWorldTexEff")
need(body_of(gsh, r"void GL_Shaders_Shutdown\s*\("), "GL_SelectWorldTexEff (false);", "GL_Shaders_Shutdown")
need(body_of(GL_TEXTEFF, r"void R_TextEff_SetupFrame\s*\("), "qboolean world = (r_shiny.integer || r_rusty.integer) &&",
     "R_TextEff_SetupFrame")
need(body_of(GL_TEXTEFF, r"void R_TextEff_SetupFrame\s*\("), "GL_SelectWorldTexEff (world);", "R_TextEff_SetupFrame")
# Chrome yields to the affine twin only where THIS entity draws affine:
# R_AliasWarp(e) is r_softemu_mdl_warp less the scenery-sized models it
# exempts (mdl_warp_math.h), so an exempt chromed model keeps its chrome.
need(body_of(rmain, r"static const glprogram_t \*R_AliasProgram\s*\("),
     "if (r_texeff_live && !oit && R_TextEff_AliasChromeOn () && !R_AliasWarp(e) && gl_shader_alias_texeff.program) "
     "return &gl_shader_alias_texeff;", "R_AliasProgram")
need(body_of(rmain, r"static const glprogram_t \*R_SkeletalProgram\s*\("),
     "if (r_texeff_live && !oit && R_TextEff_AliasChromeOn () && !R_AliasWarp(e) && gl_shader_skeletal_texeff.program) "
     "return &gl_shader_skeletal_texeff;", "R_SkeletalProgram")
vt = read("engine/shaders/variants.txt")
for st in ("sworld.vert", "sworld.frag", "sworld_opaque.frag", "salias.vert", "salias.frag", "sskeletal.vert"):
    if not re.search(r"^variant %s\s+texeff\s+TEXEFF=1$" % re.escape(st), vt, re.M):
        errors.append(f"variants.txt: no `variant {st} texeff TEXEFF=1` (SDL_GPU needs the blob)")
if not re.search(r"VERT_IN\(2\) in vec2 a_lmcoord;", read("engine/shaders/salias_vert.glsl")):
    errors.append("salias_vert: the immediate path streams the chrome uv as ATTR_LMCOORD (2)")

if errors:
    for e in errors:
        print("FAIL:", e)
    sys.exit(1)
print(f"PASS texteff chrome: uv maths pinned C/GLSL, off-gates in 3 stages, sampler budget "
      f"(world OIT {rows.get('sworld_oit.frag')}/16), units 16/17, {len(EXE)} jsHexen2 cvar names, wiring (#809)")
