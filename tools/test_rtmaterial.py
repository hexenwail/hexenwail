#!/usr/bin/env python3
"""Normal and gloss maps under the realtime lights (GitHub #158, slice 5).

With r_rtworld off a world material has no light direction and fakes one
(material.inc, MAT_LIGHTDIR).  Under r_rtworld every light has one, so
world_dlight.inc shades the texel's material once per light inside the sum:
relief scales that light's term, the highlight is added after the diffuse, and
the light with no direction -- the minlight floor and whatever share of the
lightmap r_rtworld keeps -- takes no relief (an ORM texel still occludes it and
reflects F0 from it).  docs/design/realtime-lighting.md, section 8.

The shader code is compiled as C++ against a GLSL shim -- material.inc's
frame, sampling and shading, world_dlight.inc's RtRelief, RtAmbient, RtFold
and ClusteredDlightMat as written -- with the light grid, the per-light term,
the shadow factor and the sun stubbed, and run on seeded cases:

  oracle   ClusteredDlightMat against an independent model of the spec over
           1500 cases: map lights (styled, shadowed, negative), dynamic lights
           (bright, dark, one-sided, out of reach), the sun, folding before
           the first dynamic light or at the end, plain and ORM materials,
           gloss on and off, and the highlight brought back to the clamped
           light's scale
  flat     a flat normal with no gloss is the slice 2 result: the material
           path returns what ClusteredDlight returns, with no highlight
  facing   a normal tilted toward a light is brighter than flat and one tilted
           away is darker, for map lights, dynamic lights and the sun alike;
           a highlight follows the light round the texel
  off      the material-free ClusteredDlight still folds as slice 2 did
  pins     both world stages take this path only under r_rtworld with a live
           grid and a material, hand it the same texel the old path read, add
           its highlight where MaterialShade's went, and keep the fixed-
           direction path for everything else; the GLES tier never sees it

Then every mutant in MUTANTS must fail one of them.
"""
from pathlib import Path
import math
import random
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
MAT = "engine/shaders/material.inc"
DLIGHT = "engine/shaders/world_dlight.inc"
FRAG = "engine/shaders/sworld_frag.glsl"
OPAQUE = "engine/shaders/sworld_opaque_frag.glsl"
FILES = (MAT, DLIGHT, FRAG, OPAQUE)


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text()


def glsl_block(text, sig, where):
    i = text.find("\n" + sig)
    if i < 0:
        raise Fail("%s: no `%s`" % (where, sig))
    o = text.index("{", i)
    depth = 0
    for k in range(o, len(text)):
        depth += text[k] == "{"
        depth -= text[k] == "}"
        if depth == 0:
            end = k + 1
            if text.startswith(";", end):
                end += 1
            return text[i + 1:end]
    raise Fail("unbalanced " + sig)


def strip_comments(t):
    return re.sub(r"/\*.*?\*/", " ", t, flags=re.S)


def to_cpp(t):
    t = strip_comments(t)
    t = re.sub(r"\bout vec3 (\w+)", r"vec3 &\1", t)
    t = re.sub(r"\binout vec3 (\w+)", r"vec3 &\1", t)
    t = re.sub(r"\.(xyz|rgb)\b", ".xyz()", t)
    t = re.sub(r"\.yzw\b", ".yzw()", t)
    t = re.sub(r"\.r\b", ".x", t)
    t = re.sub(r"\.g\b", ".y", t)
    t = re.sub(r"\.b\b", ".z", t)
    t = re.sub(r"\babs\(", "fabsf(", t)
    return t


SHIM = r"""
#include <stdio.h>
#include <math.h>
#define highp
#define SUNSHADOW
typedef unsigned int uint;
struct vec2 { float x, y; };
struct vec3 { float x, y, z; vec3 () {} explicit vec3 (float a) : x(a), y(a), z(a) {}
              vec3 (float a, float b, float c) : x(a), y(b), z(c) {} };
struct vec4 { float x, y, z, w; vec4 () {} vec4 (float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
              vec4 (vec3 a, float d) : x(a.x), y(a.y), z(a.z), w(d) {}
              vec4 (float a, vec3 b) : x(a), y(b.x), z(b.y), w(b.z) {}
              vec3 xyz () const { return vec3 (x, y, z); }
              vec3 yzw () const { return vec3 (y, z, w); } };
struct uvec4 { uint v[4]; uint operator[] (int i) const { return v[i]; } };
struct mat4 { float m[16]; };
struct mat3 { float m[9]; mat3 () {}
              explicit mat3 (float d) { for (int i = 0; i < 9; i++) m[i] = (i % 4 == 0) ? d : 0.0f; }
              mat3 (vec3 a, vec3 b, vec3 c) { m[0] = a.x; m[1] = a.y; m[2] = a.z; m[3] = b.x; m[4] = b.y;
                                              m[5] = b.z; m[6] = c.x; m[7] = c.y; m[8] = c.z; }
              explicit mat3 (const mat4 &a) {
              for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) m[c * 3 + r] = a.m[c * 4 + r]; } };
static inline vec3 operator+ (vec3 a, vec3 b) { return vec3 (a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 operator- (vec3 a, vec3 b) { return vec3 (a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 operator- (vec3 a) { return vec3 (-a.x, -a.y, -a.z); }
static inline vec3 operator* (vec3 a, vec3 b) { return vec3 (a.x * b.x, a.y * b.y, a.z * b.z); }
static inline vec3 operator* (vec3 a, float s) { return vec3 (a.x * s, a.y * s, a.z * s); }
static inline vec3 operator* (float s, vec3 a) { return a * s; }
static inline vec3 operator/ (vec3 a, float s) { return vec3 (a.x / s, a.y / s, a.z / s); }
static inline vec4 operator* (float s, vec4 a) { return vec4 (a.x * s, a.y * s, a.z * s, a.w * s); }
static inline vec3 &operator+= (vec3 &a, vec3 b) { a = a + b; return a; }
static inline vec3 &operator*= (vec3 &a, vec3 b) { a = a * b; return a; }
static inline vec3 &operator*= (vec3 &a, float s) { a = a * s; return a; }
static inline vec3 &operator/= (vec3 &a, float s) { a = a / s; return a; }
static inline bool operator!= (vec3 a, vec3 b) { return a.x != b.x || a.y != b.y || a.z != b.z; }
static inline float dot (vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 cross (vec3 a, vec3 b) { return vec3 (a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                                                         a.x * b.y - a.y * b.x); }
static inline float length (vec3 a) { return sqrtf (dot (a, a)); }
static inline vec3 normalize (vec3 a) { return a / length (a); }
static inline float inversesqrt (float a) { return 1.0f / sqrtf (a); }
static inline float max (float a, float b) { return a > b ? a : b; }
static inline float min (float a, float b) { return a < b ? a : b; }
static inline vec3 max (vec3 a, vec3 b) { return vec3 (max (a.x, b.x), max (a.y, b.y), max (a.z, b.z)); }
static inline vec3 min (vec3 a, vec3 b) { return vec3 (min (a.x, b.x), min (a.y, b.y), min (a.z, b.z)); }
static inline float clamp (float x, float a, float b) { return min (max (x, a), b); }
static inline float mix (float a, float b, float t) { return a + (b - a) * t; }
static inline vec3 mix (vec3 a, vec3 b, float t) { return a + (b - a) * t; }
static inline float smoothstep (float a, float b, float x) { float t = clamp ((x - a) / (b - a), 0.0f, 1.0f);
                                                             return t * t * (3.0f - 2.0f * t); }
static inline mat3 transpose (const mat3 &a) { mat3 t; for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++)
                                                 t.m[c * 3 + r] = a.m[r * 3 + c]; return t; }
static inline vec3 operator* (const mat3 &a, vec3 v) {
    return vec3 (a.m[0] * v.x + a.m[3] * v.y + a.m[6] * v.z, a.m[1] * v.x + a.m[4] * v.y + a.m[7] * v.z,
                 a.m[2] * v.x + a.m[5] * v.y + a.m[8] * v.z); }
static inline vec3 operator* (vec3 v, const mat3 &a) {
    return vec3 (a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z, a.m[3] * v.x + a.m[4] * v.y + a.m[5] * v.z,
                 a.m[6] * v.x + a.m[7] * v.y + a.m[8] * v.z); }
static inline vec4 operator* (const mat4 &a, vec4 v) { float o[4];
    for (int r = 0; r < 4; r++) o[r] = a.m[r] * v.x + a.m[4 + r] * v.y + a.m[8 + r] * v.z + a.m[12 + r] * v.w;
    return vec4 (o[0], o[1], o[2], o[3]); }
static inline int findLSB (uint b) { return __builtin_ctz (b); }
/* the fragment's derivatives */
static vec3 dpdx, dpdy; static vec2 duvdx, duvdy;
static inline vec3 dFdx (vec3) { return dpdx; }
static inline vec3 dFdy (vec3) { return dpdy; }
static inline vec2 dFdx (vec2) { return duvdx; }
static inline vec2 dFdy (vec2) { return duvdy; }
struct sampler2D { vec3 v; };
static inline vec4 texture (sampler2D s, vec2) { return vec4 (s.v, 1.0f); }
/* the light grid and the frame's uniforms */
struct Light { vec3 origin; float radius; vec3 color; float minlight; vec3 spotdir; float spotcos; vec4 rt;
               float shadow; };
static Light Lights[128];
static float LightStyles[64];
static uvec4 grid_mask;
static inline uvec4 LightGridMask (vec3) { return grid_mask; }
static mat4 u_lightview;
static vec4 u_rtworld, u_dlsparams, u_sundir, u_suncolor;
static vec3 u_rtmin;
static float u_dlight_scale, u_dlight_onesided;
static inline vec3 DlShadowWorldPos (vec3 p) { return p; }
static inline float DlShadowFactor (int i, vec3, vec3) { return Lights[i].shadow; }
static inline float RTLightTerm (vec3, vec3, vec3, float, float, float, vec4 rt) { return rt.x; }
static inline vec3 SunTerm (vec3, vec3) { return u_suncolor.xyz (); }
"""

DRIVER = r"""
static vec3 rd3 () { vec3 v; scanf ("%f %f %f", &v.x, &v.y, &v.z); return v; }
static vec4 rd4 () { vec4 v; scanf ("%f %f %f %f", &v.x, &v.y, &v.z, &v.w); return v; }
int main (void)
{
    int ncase;
    scanf ("%d", &ncase);
    for (int k = 0; k < ncase; k++)
    {
        int n, on, orm;
        float r[9];
        for (int i = 0; i < 9; i++) scanf ("%f", &r[i]);
        for (int i = 0; i < 16; i++) u_lightview.m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
        for (int c = 0; c < 3; c++) for (int w = 0; w < 3; w++) u_lightview.m[c * 4 + w] = r[c * 3 + w];
        dpdx = rd3 (); dpdy = rd3 ();
        scanf ("%f %f %f %f", &duvdx.x, &duvdx.y, &duvdy.x, &duvdy.y);
        vec3 p = rd3 (), lm = rd3 ();
        u_rtworld = rd4 (); u_dlsparams = rd4 (); u_sundir = rd4 (); u_suncolor = rd4 ();
        u_rtmin = rd3 ();
        scanf ("%f %f", &u_dlight_scale, &u_dlight_onesided);
        for (int i = 0; i < 64; i++) scanf ("%f", &LightStyles[i]);
        for (int i = 0; i < 4; i++) scanf ("%u", &grid_mask.v[i]);
        scanf ("%d", &n);
        for (int i = 0; i < n; i++)
        {
            Light &l = Lights[i];
            l.origin = rd3 (); scanf ("%f", &l.radius); l.color = rd3 (); scanf ("%f", &l.minlight);
            l.spotdir = rd3 (); scanf ("%f", &l.spotcos); l.rt = rd4 (); scanf ("%f", &l.shadow);
        }
        RtMaterial m;
        scanf ("%d %d", &on, &orm);
        m.on = on; m.orm = orm;
        m.t.n = rd3 (); m.t.surf = rd3 (); m.params = rd3 (); m.albedo = rd3 ();
        m.TBN = MaterialFrame (p, vec2 ());
        vec3 spec;
        vec3 o = ClusteredDlightMat (lm, p, m, spec);
        vec3 plain = ClusteredDlight (lm, p);
        printf ("%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", o.x, o.y, o.z, spec.x, spec.y, spec.z,
                plain.x, plain.y, plain.z);
    }
    return 0;
}
"""


def program(texts):
    mt, dl = texts[MAT], texts[DLIGHT]
    parts = []
    for name in ("MAT_LIGHTDIR", "MAT_GRAZE", "MAT_MAXGAIN"):
        m = re.search(r"const (?:float|vec3) %s = [^;]*;" % name, mt)
        if not m:
            raise Fail("material.inc: no const %s" % name)
        parts.append(m.group(0))
    for sig in ("mat3 CotangentFrame(", "highp vec3 MaterialUnit(", "mat3 MaterialFrame(",
                "highp vec4 MaterialORM(", "struct MatTexel {", "highp vec4 MaterialEval("):
        parts.append(glsl_block(mt, sig, "material.inc"))
    for sig in ("struct RtMaterial {", "highp vec4 RtRelief(", "highp vec4 RtAmbient(", "vec3 RtFold(",
                "vec3 ClusteredDlightMat(", "vec3 ClusteredDlight("):
        parts.append(glsl_block(dl, sig, "world_dlight.inc"))
    return SHIM + "\n".join(to_cpp(p) for p in parts) + DRIVER


def build_run(cxx, td, prog, stdin):
    src, exe = Path(td) / "m.cpp", Path(td) / "m"
    src.write_text(prog)
    r = subprocess.run([cxx, "-std=c++11", "-O1", "-w", "-o", str(exe), str(src), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr[-2000:])
    r = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise Fail("exited %d:\n%s" % (r.returncode, r.stderr[-800:]))
    return [list(map(float, line.split())) for line in r.stdout.strip().split("\n")]


# ------------------------------------------------------------- the oracle

def add(a, b): return [x + y for x, y in zip(a, b)]
def sub(a, b): return [x - y for x, y in zip(a, b)]
def mul(a, s): return [x * s for x in a]
def cmul(a, b): return [x * y for x, y in zip(a, b)]
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def unit(a): return mul(a, 1.0 / math.sqrt(max(dot(a, a), 1e-16)))
def clamp(x, a, b): return min(max(x, a), b)


def smoothstep(a, b, x):
    t = clamp((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def frame(c):
    """The texel's tangent frame and the face normal toward the eye, as
    MaterialFrame and ClusteredDlight each build them."""
    Ng = unit(cross(c["dpdx"], c["dpdy"]))
    if dot(Ng, c["p"]) > 0:
        Ng = mul(Ng, -1)
    dp1, dp2 = c["dpdx"], c["dpdy"]
    (u1, v1), (u2, v2) = c["duvdx"], c["duvdy"]
    dp2perp, dp1perp = cross(dp2, Ng), cross(Ng, dp1)
    T = add(mul(dp2perp, u1), mul(dp1perp, u2))
    B = add(mul(dp2perp, v1), mul(dp1perp, v2))
    d = max(dot(T, T), dot(B, B))
    inv = 1 / math.sqrt(d) if d > 0 else 0.0
    return (mul(T, inv), mul(B, inv), Ng), Ng


def shade(c, TBN, L):
    """One light's (relief, highlight) for the texel, from direction L in eye
    space: the documented contract of MaterialEval, written out."""
    m = c["mat"]
    Lt = unit([dot(L, a) for a in TBN])
    n = m["n"]
    w = smoothstep(0, 0.35, Lt[2])
    ratio = min(max(dot(n, Lt), 0) / max(Lt[2], 1e-4), 4.0)
    diffuse = 1 + (ratio - 1) * w
    if m["orm"]:
        V = unit([dot(mul(c["p"], -1), a) for a in TBN])
        orm = m["surf"]
        if m["params"][1] <= 0:
            return diffuse * orm[0], [0.0] * 3
        F0 = [0.04 + (a - 0.04) * orm[2] for a in m["albedo"]]
        direct = 0.5 * w
        spec = mul(F0, 1 - direct)
        kd = 0.96 * (1 - orm[2])
        NoL, NoV = dot(n, Lt), dot(n, V)
        if direct > 0 and NoL > 0 and NoV > 0:
            H = unit(add(Lt, V))
            NoH = clamp(dot(n, H), 0, 1)
            f = 1 - clamp(dot(V, H), 0, 1)
            Fc = f ** 5
            F = [x + (1 - x) * Fc for x in F0]
            kd *= 1 - direct * Fc
            a = max(orm[1] * orm[1], 0.04)
            a2 = a * a
            dd = 1 + (a2 - 1) * NoH * NoH
            D = a2 / (dd * dd)
            gv = NoL * math.sqrt(a2 + (1 - a2) * NoV * NoV)
            gl = NoV * math.sqrt(a2 + (1 - a2) * NoL * NoL)
            vis = 0.5 * NoL / max(gv + gl, 1e-6)
            spec = add(spec, mul(F, direct * D * vis))
        return orm[0] * diffuse * kd, mul(spec, orm[0] * m["params"][1])
    spec = [0.0] * 3
    if m["params"][1] > 0:
        V = [dot(unit(mul(c["p"], -1)), a) for a in TBN]
        H = unit(add(Lt, V))
        s = max(dot(n, H), 0) ** m["params"][2]
        spec = mul(m["surf"], s * m["params"][1] * w)
    return diffuse, spec


def ambient(c):
    m = c["mat"]
    if not m["orm"]:
        return 1.0, [0.0] * 3
    orm = m["surf"]
    if m["params"][1] <= 0:
        return orm[0], [0.0] * 3
    F0 = [0.04 + (a - 0.04) * orm[2] for a in m["albedo"]]
    return orm[0] * 0.96 * (1 - orm[2]), mul(F0, orm[0] * m["params"][1])


def view(c, v, w=1.0):
    R = c["R"]   # column-major 3x3 of u_lightview
    return [R[0 + r] * v[0] + R[3 + r] * v[1] + R[6 + r] * v[2] for r in range(3)]


def oracle(c):
    TBN, N = frame(c)
    on = c["mat"]["on"]
    p, sc = c["p"], c["scale"]
    lm = list(c["lm"])
    folded = c["rtworld"][0] < 0.5
    rtsum, rtspec, spec = [0.0] * 3, [0.0] * 3, [0.0] * 3

    def fold(lm):
        nonlocal spec
        lit = mul(rtsum, sc)
        if not on:
            return [max(a + b, m) for a, b, m in zip(lm, lit, c["rtmin"])]
        amb = [max(a + b, m) - b for a, b, m in zip(lm, lit, c["rtmin"])]
        ax, ay = ambient(c)
        spec = add(spec, add(cmul(amb, ay), mul(rtspec, sc)))
        return add(mul(amb, ax), lit)

    if not folded and c["sundir"][3] > 0:
        rtsum = list(c["suncolor"][:3])
        if on and any(rtsum):
            r, s = shade(c, TBN, view(c, c["sundir"][:3]))
            rtspec = cmul(rtsum, s)
            rtsum = mul(rtsum, r)
    for i in sorted(c["active"]):
        L = c["lights"][i]
        lpos = view(c, L["origin"])
        lpos = add(lpos, c["T"])
        if L["rt"][3] >= 0:
            t = L["rt"][0]
            if c["dls"] > 0 and t != 0:
                t *= L["shadow"]
            col = mul(L["color"], t * c["styles"][int(L["rt"][3])])
            if on and t > 0:
                r, s = shade(c, TBN, sub(lpos, p))
                rtspec = add(rtspec, cmul(col, s))
                col = mul(col, r)
            rtsum = add(rtsum, col)
            continue
        if not folded:
            lm = fold(lm)
            folded = True
        pdist = dot(sub(lpos, p), N)
        if c["onesided"] > 0 and pdist < -c["onesided"]:
            continue
        rad = L["radius"] - abs(pdist)
        ml = L["minlight"]
        if rad < ml:
            continue
        d = math.sqrt(dot(*(2 * [sub(sub(lpos, mul(N, pdist)), p)])))
        if d >= rad - ml:
            continue
        a = mul(L["color"], (rad - d) * sc)
        if c["dls"] > 0:
            a = mul(a, L["shadow"])
        if on and sum(a) > 0:
            r, s = shade(c, TBN, sub(lpos, p))
            spec = add(spec, cmul(a, s))
            a = mul(a, r)
        lm = [max(x + y, 0.0) for x, y in zip(lm, a)]
    if not folded:
        lm = fold(lm)
    # scaled as a whole past 1, not clipped per channel (lm_ceiling.h, #1310)
    peak = max(1.0, max(lm))
    return [x / peak for x in lm], mul(spec, 1 / peak)


# ------------------------------------------------------------- the cases

def rotation(rnd):
    ax = unit([rnd.gauss(0, 1) for _ in range(3)])
    ang = rnd.uniform(0, math.pi)
    c, s = math.cos(ang), math.sin(ang)
    x, y, z = ax
    R = [[c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
         [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
         [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)]]
    return [R[r][col] for col in range(3) for r in range(3)]


def make_case(rnd, kind="any"):
    c = {"R": rotation(rnd), "T": [0.0] * 3}
    # A face seen in front of the eye: a point, a normal toward the eye, and
    # screen derivatives spanning the face.
    p = [rnd.uniform(-300, 300), rnd.uniform(-300, 300), -rnd.uniform(40, 1500)]
    n = unit([rnd.gauss(0, 1) for _ in range(3)])
    if dot(n, p) > 0:
        n = mul(n, -1)
    a = unit(cross(n, [0.3, 0.9, 0.1]))
    b = cross(n, a)
    s = rnd.uniform(0.2, 3)
    c.update(p=p, face=n, dpdx=mul(a, s), dpdy=mul(b, s * rnd.uniform(0.5, 2)),
             duvdx=[rnd.uniform(0.2, 1) * rnd.choice([-1, 1]), rnd.uniform(-0.2, 0.2)],
             duvdy=[rnd.uniform(-0.2, 0.2), rnd.uniform(0.2, 1) * rnd.choice([-1, 1])])
    c["lm"] = [rnd.choice([0.0, rnd.uniform(0, 0.6)]) for _ in range(3)]
    c["rtworld"] = [1.0 if kind != "off" else 0.0, 0.0, 0.0, 0.0]
    c["dls"] = rnd.choice([0.0, 1.0])
    c["sundir"] = [*unit([rnd.gauss(0, 1) for _ in range(3)]), float(rnd.random() < 0.4)]
    c["suncolor"] = [rnd.uniform(0, 0.5) for _ in range(3)] + [0.0]
    c["rtmin"] = [rnd.choice([0.0, rnd.uniform(0, 0.2)])] * 3
    c["scale"] = rnd.uniform(0.002, 0.006)
    c["onesided"] = rnd.choice([0.0, 0.0, 8.0])
    c["styles"] = [rnd.choice([1.0, rnd.uniform(0, 2)]) for _ in range(64)]
    lights = []
    for i in range(rnd.randint(1, 10)):
        d = unit([rnd.gauss(0, 1) for _ in range(3)])
        if rnd.random() < 0.8 and dot(d, n) < 0:
            d = mul(d, -1)            # mostly in front of the face
        dist = rnd.uniform(5, 300)
        # origins are in world space; the view applies u_lightview's rotation
        eye = add(p, mul(d, dist))
        R = c["R"]
        world = [R[3 * col + 0] * eye[0] + R[3 * col + 1] * eye[1] + R[3 * col + 2] * eye[2] for col in range(3)]
        dyn = rnd.random() < 0.35
        L = {"origin": world, "radius": rnd.uniform(50, 400),
             "color": [rnd.uniform(0, 1) for _ in range(3)], "minlight": rnd.choice([0.0, 4.0]),
             "spotdir": [0.0, 0.0, 1.0], "spotcos": 0.0, "shadow": rnd.choice([1.0, 0.5, 0.0])}
        if dyn:
            if rnd.random() < 0.2:
                L["color"] = mul(L["color"], -1)   # dark light
            L["rt"] = [0.0, 0.0, 0.0, -1.0]
        else:
            t = rnd.choice([0.0, rnd.uniform(0, 300), -rnd.uniform(0, 100)])
            L["rt"] = [t, 0.0, 0.0, float(rnd.randrange(64))]
        lights.append(L)
    # map lights first, as the gather packs them
    lights.sort(key=lambda L: L["rt"][3] < 0)
    c["lights"] = lights
    c["active"] = [i for i in range(len(lights)) if rnd.random() < 0.9]
    orm = rnd.random() < 0.3
    tilt = [rnd.gauss(0, 0.6), rnd.gauss(0, 0.6), 1.0]
    m = {"on": kind != "off" and rnd.random() < 0.85, "orm": orm,
         "n": unit(tilt) if rnd.random() < 0.8 else [0.0, 0.0, 1.0],
         "surf": [rnd.uniform(0, 1) for _ in range(3)],
         "params": [1.0, rnd.choice([0.0, rnd.uniform(0.2, 2)]), rnd.choice([1.0, 16.0, 64.0])],
         "albedo": [rnd.uniform(0, 1) for _ in range(3)]}
    c["mat"] = m
    return c


def serialise(c):
    v = list(c["R"]) + c["dpdx"] + c["dpdy"] + c["duvdx"] + c["duvdy"] + c["p"] + c["lm"]
    v += c["rtworld"] + [c["dls"], 0, 0, 0] + c["sundir"] + c["suncolor"] + c["rtmin"]
    v += [c["scale"], c["onesided"]] + c["styles"]
    mask = [0, 0, 0, 0]
    for i in c["active"]:
        mask[i >> 5] |= 1 << (i & 31)
    out = " ".join(repr(float(x)) for x in v) + " " + " ".join(str(x) for x in mask)
    out += " %d" % len(c["lights"])
    for L in c["lights"]:
        out += " " + " ".join(repr(float(x)) for x in L["origin"] + [L["radius"]] + L["color"] + [L["minlight"]]
                              + L["spotdir"] + [L["spotcos"]] + L["rt"] + [L["shadow"]])
    m = c["mat"]
    out += " %d %d " % (m["on"], m["orm"])
    out += " ".join(repr(float(x)) for x in m["n"] + m["surf"] + m["params"] + m["albedo"])
    return out + "\n"


def close(a, b, tol=2e-4):
    return all(abs(x - y) <= tol * max(1.0, abs(y)) for x, y in zip(a, b))


def run(cxx, td, texts, cases):
    stdin = "%d\n" % len(cases) + "".join(serialise(c) for c in cases)
    return build_run(cxx, td, program(texts), stdin)


def check_oracle(cxx, td, texts):
    rnd = random.Random(1585)
    cases = [make_case(rnd) for _ in range(1500)] + [make_case(rnd, "off") for _ in range(200)]
    rows = run(cxx, td, texts, cases)
    errors, shaded = [], 0
    for c, g in zip(cases, rows):
        lm, spec = oracle(c)
        if not close(g[0:3], lm) or not close(g[3:6], spec):
            errors.append("ClusteredDlightMat %s / %s, want %s / %s (material %s, orm %s)"
                          % (g[0:3], g[3:6], lm, spec, c["mat"]["on"], c["mat"]["orm"]))
        c2 = dict(c, mat=dict(c["mat"], on=False))
        if not close(g[6:9], oracle(c2)[0]):
            errors.append("ClusteredDlight %s, want %s" % (g[6:9], oracle(c2)[0]))
        shaded += c["mat"]["on"] and lm != oracle(c2)[0]
    if shaded < 300:
        errors.append("only %d cases where the material changed the light; the cases have gone blind" % shaded)
    if errors:
        raise Fail("oracle (%d of %d wrong):\n  " % (len(errors), len(cases)) + "\n  ".join(errors[:6]))


def check_flat(cxx, td, texts):
    """A flat normal with no gloss must be exactly slice 2: nothing to shade."""
    rnd = random.Random(2158)
    cases = []
    for _ in range(600):
        c = make_case(rnd)
        c["mat"].update(on=True, orm=False, n=[0.0, 0.0, 1.0], params=[1.0, 0.0, 16.0])
        cases.append(c)
    rows = run(cxx, td, texts, cases)
    for c, g in zip(cases, rows):
        if not close(g[0:3], g[6:9], 1e-5) or any(g[3:6]):
            raise Fail("flat: a flat map with no gloss gave %s + %s, slice 2 gives %s" % (g[0:3], g[3:6], g[6:9]))


def check_facing(cxx, td, texts):
    """One light in front of the face, the normal tilted toward it, away
    from it, or not at all: brighter, darker, the same -- for a map light, a
    dynamic light and the sun."""
    rnd = random.Random(3158)
    cases, meta = [], []
    for kind in ("map", "dyn", "sun"):
        for _ in range(60):
            c = make_case(rnd)
            TBN, N = frame(c)
            # a light 60 degrees off the face, along the frame's tangent
            Le = unit(add(mul(N, 0.5), mul(unit(TBN[0]), 0.866)))
            c.update(lm=[0.0] * 3, rtmin=[0.0] * 3, dls=0.0, onesided=0.0,
                     sundir=[0.0, 0.0, 0.0, 0.0], styles=[1.0] * 64, active=[0])
            eye = add(c["p"], mul(Le, 40.0))
            R = c["R"]
            world = [R[3 * col + 0] * eye[0] + R[3 * col + 1] * eye[1] + R[3 * col + 2] * eye[2] for col in range(3)]
            L = {"origin": world, "radius": 400.0, "color": [1.0, 1.0, 1.0], "minlight": 0.0,
                 "spotdir": [0.0, 0.0, 1.0], "spotcos": 0.0, "shadow": 1.0, "rt": [60.0, 0, 0, 0.0]}
            if kind == "dyn":
                L["rt"] = [0.0, 0.0, 0.0, -1.0]
                L["color"] = [0.5, 0.5, 0.5]
            if kind == "sun":
                L["rt"] = [0.0, 0.0, 0.0, 0.0]
                Rt = c["R"]
                wd = [Rt[3 * col + 0] * Le[0] + Rt[3 * col + 1] * Le[1] + Rt[3 * col + 2] * Le[2] for col in range(3)]
                c["sundir"] = wd + [1.0]
                c["suncolor"] = [60.0, 60.0, 60.0, 0.0]
            c["lights"] = [L]
            for tilt, sign in (([0.6, 0, 1], 1), ([-0.6, 0, 1], -1), ([0, 0, 1], 0)):
                cc = dict(c, mat=dict(c["mat"], on=True, orm=False, n=unit(tilt), params=[1.0, 0.0, 16.0]))
                cases.append(cc)
                meta.append((kind, sign))
    rows = run(cxx, td, texts, cases)
    for i in range(0, len(rows), 3):
        kind = meta[i][0]
        up, down, flat = rows[i][0], rows[i + 1][0], rows[i + 2][0]
        if flat <= 0 or flat >= 1:
            continue
        if not (up > flat > down):
            raise Fail("facing (%s light): toward %g, away %g, flat %g -- relief does not follow the light"
                       % (kind, up, down, flat))
    # a highlight peaks where the light reflects into the eye
    if any(r[3] != 0 for r in rows):
        raise Fail("facing: no gloss, yet a highlight")


def check_pins(texts):
    errors = []
    dl = strip_comments(texts[DLIGHT])
    cd = glsl_block(dl, "vec3 ClusteredDlight(", "world_dlight.inc")
    if not re.search(r"m\.on = false;.*return ClusteredDlightMat\(lm, p, m, spec\);", cd, re.S):
        errors.append("world_dlight.inc: ClusteredDlight must be ClusteredDlightMat with the material off")
    at = glsl_block(dl, "RtMaterial RtMaterialAt(", "world_dlight.inc")
    for s in ("m.on = true;", "m.t = MaterialSample(normtex, surfaceTex, uv, params);",
              "m.TBN = MaterialFrame(p, fuv);", "m.params = params;", "m.orm = orm;", "m.albedo = albedo;"):
        if s not in at:
            errors.append("RtMaterialAt: no `%s`" % s)
    # fuv: the surface's own coordinate, which the frame is taken from; the
    # maps are read at uv, which offset mapping moves (#1304 M1).
    for f, uv, fuv in ((FRAG, "uv", "suv"), (OPAQUE, "tc", "stc")):
        t = strip_comments(texts[f])
        if not re.search(
                r"if \(u_rtworld\.x > 0\.5\) lm\.rgb \*= u_rtworld\.y;\s*"
                r"bool rtORM = u_wfmaterial\.w > 0\.5;\s*"
                r"bool rtmat = u_rtworld\.x > 0\.5 && u_dlight_scale > 0\.0 &&\s*"
                r"\(u_material\.x > 0\.0 \|\| u_material\.y > 0\.0\) &&\s*"
                r"\(!rtORM \|\| max\(u_lightdebug\.x, u_lightdebug\.y\) < 0\.5\);\s*"
                r"vec3 rtspec = vec3\(0\.0\);\s*"
                r"if \(rtmat\) lm\.rgb = ClusteredDlightMat\(lm\.rgb, v_eyepos,\s*"
                r"RtMaterialAt\(u_texture3, u_texture4, %s, %s, v_eyepos,\s*u_material, rtORM, tex\.rgb\), rtspec\);\s*"
                r"else if \(u_dlight_scale > 0\.0\) lm\.rgb = ClusteredDlight\(lm\.rgb, v_eyepos\);\s*"
                r"else if \(u_rtworld\.x > 0\.5\) lm\.rgb = max\(lm\.rgb, u_rtmin\);\s*#endif" % (uv, fuv), t):
            errors.append("%s: the realtime material path must run only under r_rtworld with a live grid "
                          "and a material, on the texel the fixed-direction path reads" % f)
        if not re.search(r"bool useORM = u_wfmaterial\.w > 0\.5;\s*#ifndef GL_ES\s*"
                         r"if \(rtmat\) matspec = rtspec \* \(1\.0 - u_lightdebug\.y\);\s*else\s*#endif\s*"
                         r"if \(\(u_material\.x > 0\.0 \|\| u_material\.y > 0\.0\) &&", t):
            errors.append("%s: the per-light highlight must take MaterialShade's place, and only there" % f)
        # the baked-light path for r_rtworld 0: the fixed direction, or the
        # deluxemap's through MaterialShadeLt (#1304 L3; test_deluxemaps.py)
        if len(re.findall(r"MaterialShade(?:Lt)?\(u_texture3, u_texture4, %s, %s," % (uv, fuv), t)) < 1:
            errors.append("%s: the fixed-direction MaterialShade must stay for r_rtworld 0" % f)
        # the whole realtime block is desktop-only: ClusteredDlight is
        i = t.find("bool rtmat")
        j = t.rfind("#ifndef GL_ES", 0, i)
        if i < 0 or j < 0 or "#endif" in t[j:i]:
            errors.append("%s: rtmat must sit inside the GL_ES fence" % f)
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    (DLIGHT, "relief: light from the wrong side", "highp vec4 r = RtRelief(m, p, lpos - p);\n                    rtspec",
     "highp vec4 r = RtRelief(m, p, p - lpos);\n                    rtspec"),
    (DLIGHT, "relief: not in the tangent frame", "MaterialUnit(L * m.TBN)", "MaterialUnit(L)"),
    (DLIGHT, "relief: map light unshaded", "                    c *= r.x;\n", ""),
    (DLIGHT, "relief: map light no highlight", "rtspec += c * r.yzw;", "rtspec += vec3(0.0);"),
    (DLIGHT, "relief: negative map light shaded", "if (m.on && t > 0.0) {", "if (m.on && t != 0.0) {"),
    (DLIGHT, "relief: sun in world space", "highp vec4 r = RtRelief(m, p, mat3(u_lightview) * u_sundir.xyz);",
     "highp vec4 r = RtRelief(m, p, u_sundir.xyz);"),
    (DLIGHT, "relief: sun unshaded", "            rtsum *= r.x;\n", ""),
    (DLIGHT, "relief: dark light shaded", "if (m.on && add.r + add.g + add.b > 0.0) {", "if (m.on) {"),
    (DLIGHT, "relief: dynamic light unshaded", "                add *= r.x;\n", ""),
    (DLIGHT, "relief: dynamic light no highlight", "spec += add * r.yzw;", "spec += vec3(0.0);"),
    (DLIGHT, "fold: map highlights dropped", "spec += amb * a.yzw + rtspec * u_dlight_scale;", "spec += amb * a.yzw;"),
    (DLIGHT, "fold: relief on the floor", "return amb * a.x + lit;", "return (amb + lit) * a.x;"),
    (DLIGHT, "fold: floor ignored", "vec3 amb = max(lm + lit, u_rtmin) - lit;", "vec3 amb = lm;"),
    (DLIGHT, "fold: material-off fold changed", "if (!m.on) return max(lm + rtsum * u_dlight_scale, u_rtmin);",
     "if (!m.on) return lm + rtsum * u_dlight_scale;"),
    (DLIGHT, "ambient: no ORM occlusion", "if (m.params.y <= 0.0) return vec4(orm.r, vec3(0.0));",
     "if (m.params.y <= 0.0) return vec4(1.0, vec3(0.0));"),
    (DLIGHT, "ambient: no F0", "mix(vec3(0.04), m.albedo, orm.b) * m.params.y", "vec3(0.0)"),
    (DLIGHT, "ambient: plain texel darkened", "if (!m.orm) return vec4(1.0, vec3(0.0));",
     "if (!m.orm) return vec4(m.t.surf.r, vec3(0.0));"),
    (DLIGHT, "spec: not brought to the clamped light", "    spec /= peak;\n", ""),
    (DLIGHT, "ceiling: clipped per channel (#1310)", "    return lm / peak;", "    return min(lm, vec3(1.0));"),
    (MAT, "eval: flat is not identity", "float ratio = min(ndotl / max(Lt.z, 1e-4), MAT_MAXGAIN);",
     "float ratio = min(ndotl / max(Lt.z, MAT_GRAZE), MAT_MAXGAIN);"),
    (MAT, "eval: no graze fade", "float diffuse = mix(1.0, ratio, w);", "float diffuse = ratio;"),
    (FRAG, "stage: on without r_rtworld", "bool rtmat = u_rtworld.x > 0.5 && u_dlight_scale > 0.0 &&",
     "bool rtmat = u_dlight_scale > 0.0 &&"),
    (FRAG, "stage: highlight twice", "    if (rtmat) matspec = rtspec * (1.0 - u_lightdebug.y);\n    else\n", ""),
    (OPAQUE, "stage: warped uv on the opaque stage", "RtMaterialAt(u_texture3, u_texture4, tc, stc, v_eyepos,",
     "RtMaterialAt(u_texture3, u_texture4, v_texcoord, stc, v_eyepos,"),
    (OPAQUE, "stage: fixed path dropped", "    else\n#endif\n    if ((u_material.x > 0.0 || u_material.y > 0.0) &&",
     "    else\n#endif\n    if (false && (u_material.x > 0.0 || u_material.y > 0.0) &&"),
]


def run_all(cxx, td, texts):
    check_pins(texts)
    check_oracle(cxx, td, texts)
    check_flat(cxx, td, texts)
    check_facing(cxx, td, texts)


def main():
    cxx = shutil.which("g++") or shutil.which("c++") or shutil.which("clang++")
    if not cxx:
        sys.exit("FAIL: needs a C++ compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cxx, td, base)
        except Fail as f:
            sys.exit("FAIL: realtime normal and gloss maps (#158 slice 5):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            texts = dict(base)
            texts[rel] = base[rel].replace(old, new)
            try:
                run_all(cxx, td, texts)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS realtime normal and gloss maps (#158 slice 5): ClusteredDlightMat runs against the oracle, "
          "a flat map is slice 2, relief follows every kind of light, the stages are pinned; %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
