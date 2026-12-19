#!/usr/bin/env python3
"""Offset and relief mapping on world surfaces (r_offsetmapping, #1304 M1).

The height is the normal map's alpha (1 at the surface, 0 deepest), and the
read moves along the view ray's tangent projection by up to
r_offsetmapping_scale texture repeats -- FTEQW's offsetmap(), which is
DarkPlaces'.  material.inc, OffsetMapUV.

The shader code is compiled as C++ against a GLSL shim -- material.inc's
CotangentFrame, MaterialUnit, MaterialFrame and OffsetMapUV as written, once
per tier (the ES tier marches in fewer steps) -- with the normal map replaced
by a height function, and run on seeded cases:

  still     a height of 1 everywhere (the flat sentinel, a _norm with no
            alpha) returns the coordinate bit for bit, in both modes
  level     a constant height c lands exactly (1 - c) of the full depth down
            the ray, in both modes: the offset is -V.xy * scale * (1 - c)
  oracle    mode 1 against FTEQW's three pull-backs written out
            independently, on a brick height field
  relief    mode 2 against a fine march of the same ray through the same
            field: the crossing it finds is the first one, within the
            bisection's last step
  physics   the sign and size of the shift against the true ray-plane
            geometry, for a near-normal view of a sunken plane: a deeper texel
            is further from the eye
  plumbing  GL_OffsetMapParams, lifted from gl_rsurf.c and compiled: the mode
            is 0 without material maps, and otherwise r_offsetmapping held to
            0..2 (NaN and negatives off); the scale passes through
  pins      the cvars, their registration, the frame setter and its call,
            WorldFrag's member and alias, both world stages reading the offset
            coordinate before the diffuse fetch and keeping the frame on the
            surface's own one, the lightmap untouched, the menu row and USAGE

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
FRAG = "engine/shaders/sworld_frag.glsl"
OPAQUE = "engine/shaders/sworld_opaque_frag.glsl"
WORLD = "engine/shaders/world.inc"
DLIGHT = "engine/shaders/world_dlight.inc"
RSURF = "engine/hexen2/gl_rsurf.c"
RMAIN = "engine/hexen2/gl_rmain.c"
RMISC = "engine/hexen2/gl_rmisc.c"
UNIC = "engine/h2shared/gl_uniforms.c"
UNIH = "engine/h2shared/gl_uniforms.h"
MENU = "engine/hexen2/menu.c"
USAGE = "USAGE.md"
FILES = (MAT, FRAG, OPAQUE, WORLD, DLIGHT, RSURF, RMAIN, RMISC, UNIC, UNIH, MENU, USAGE)


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text()


def block(text, sig, where):
    i = text.find("\n" + sig)
    if i < 0:
        raise Fail("%s: no `%s`" % (where, sig))
    o = text.index("{", i)
    depth = 0
    for k in range(o, len(text)):
        depth += text[k] == "{"
        depth -= text[k] == "}"
        if depth == 0:
            return text[i + 1:k + 1]
    raise Fail("unbalanced " + sig)


def strip_comments(t):
    return re.sub(r"/\*.*?\*/", " ", t, flags=re.S)


def tier_defines(mt, es):
    """material.inc's #ifdef GL_ES step counts, for one tier."""
    m = re.search(r"#ifdef GL_ES\s*(.*?)#else\s*(.*?)#endif", mt, re.S)
    if not m or "OFFSETMAP_LINEAR" not in m.group(1):
        raise Fail("material.inc: no GL_ES / desktop OFFSETMAP_LINEAR / OFFSETMAP_REFINE pair")
    return m.group(1 if es else 2)


SHIM = r"""
#include <stdio.h>
#include <math.h>
#define highp
struct vec2 { float x, y; vec2 () {} vec2 (float a, float b) : x(a), y(b) {} };
struct vec3 { float x, y, z; vec3 () {} explicit vec3 (float a) : x(a), y(a), z(a) {}
              vec3 (float a, float b, float c) : x(a), y(b), z(c) {}
              vec3 (vec2 a, float c) : x(a.x), y(a.y), z(c) {}
              vec2 xy () const { return vec2 (x, y); } };
struct vec4 { float x, y, z, w; float a; vec4 (float h) : x(0), y(0), z(1), w(h), a(h) {} };
struct mat3 { float m[9]; mat3 (vec3 a, vec3 b, vec3 c) { m[0] = a.x; m[1] = a.y; m[2] = a.z; m[3] = b.x;
              m[4] = b.y; m[5] = b.z; m[6] = c.x; m[7] = c.y; m[8] = c.z; } };
static inline vec2 operator+ (vec2 a, vec2 b) { return vec2 (a.x + b.x, a.y + b.y); }
static inline vec2 operator- (vec2 a) { return vec2 (-a.x, -a.y); }
static inline vec2 operator* (vec2 a, float s) { return vec2 (a.x * s, a.y * s); }
static inline vec2 operator/ (vec2 a, float s) { return vec2 (a.x / s, a.y / s); }
static inline vec2 &operator*= (vec2 &a, float s) { a = a * s; return a; }
static inline vec2 &operator-= (vec2 &a, vec2 b) { a = vec2 (a.x - b.x, a.y - b.y); return a; }
static inline vec3 operator+ (vec3 a, vec3 b) { return vec3 (a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 operator- (vec3 a) { return vec3 (-a.x, -a.y, -a.z); }
static inline vec3 operator* (vec3 a, float s) { return vec3 (a.x * s, a.y * s, a.z * s); }
static inline vec3 &operator+= (vec3 &a, vec3 b) { a = a + b; return a; }
static inline float dot (vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 cross (vec3 a, vec3 b) { return vec3 (a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                                                         a.x * b.y - a.y * b.x); }
static inline float inversesqrt (float a) { return 1.0f / sqrtf (a); }
static inline float max (float a, float b) { return a > b ? a : b; }
static inline float min (float a, float b) { return a < b ? a : b; }
static inline float step (float e, float x) { return x < e ? 0.0f : 1.0f; }
static inline vec3 operator* (vec3 v, const mat3 &a) {
    return vec3 (a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z, a.m[3] * v.x + a.m[4] * v.y + a.m[5] * v.z,
                 a.m[6] * v.x + a.m[7] * v.y + a.m[8] * v.z); }
/* the fragment's derivatives */
static vec3 dpdx, dpdy; static vec2 duvdx, duvdy;
static inline vec3 dFdx (vec3) { return dpdx; }
static inline vec3 dFdy (vec3) { return dpdy; }
static inline vec2 dFdx (vec2) { return duvdx; }
static inline vec2 dFdy (vec2) { return duvdy; }
/* the normal map's alpha: a height function of the coordinate */
struct sampler2D { int kind; float c; };
static int reads;
static float Height (sampler2D s, vec2 uv)
{
    if (s.kind == 0) return s.c;                     /* level */
    float u = uv.x - floorf (uv.x), v = uv.y - floorf (uv.y);
    if (s.kind == 1) {                               /* bricks: 4 courses, mortar 0.2, bevelled */
        float row = floorf (v * 4.0f);
        float bu = u * 2.0f + ((int) row % 2) * 0.5f;
        float fu = bu - floorf (bu), fv = v * 4.0f - row;
        float e = min (min (fu, 1.0f - fu) * 2.0f, min (fv, 1.0f - fv) * 4.0f);
        return e < 0.1f ? 0.2f : min (1.0f, 0.2f + (e - 0.1f) * 8.0f);
    }
    return 0.5f + 0.5f * sinf (6.2831853f * u) * cosf (6.2831853f * v);   /* waves */
}
static inline vec4 textureGrad (sampler2D s, vec2 uv, vec2 dx, vec2 dy)
{
    /* the gradient must be the surface's, never the offset coordinate's */
    if (dx.x != duvdx.x || dx.y != duvdx.y || dy.x != duvdy.x || dy.y != duvdy.y) reads += 1000;
    reads++;
    return vec4 (Height (s, uv));
}
"""

DRIVER = r"""
int main (void)
{
    int n;
    scanf ("%d", &n);
    for (int k = 0; k < n; k++)
    {
        sampler2D s; float mode, scale; vec3 p; vec2 uv;
        scanf ("%d %f %f %f", &s.kind, &s.c, &mode, &scale);
        scanf ("%f %f %f %f %f %f", &dpdx.x, &dpdx.y, &dpdx.z, &dpdy.x, &dpdy.y, &dpdy.z);
        scanf ("%f %f %f %f", &duvdx.x, &duvdx.y, &duvdy.x, &duvdy.y);
        scanf ("%f %f %f %f %f", &p.x, &p.y, &p.z, &uv.x, &uv.y);
        reads = 0;
        vec2 o = OffsetMapUV (s, uv, p, mode, scale);
        printf ("%.9g %.9g %a %a %d\n", o.x, o.y, o.x, o.y, reads);
    }
    return 0;
}
"""


def to_cpp(t):
    t = strip_comments(t)
    t = re.sub(r"\.xy\b", ".xy()", t)
    t = re.sub(r"\.a\b", ".a", t)
    return t


def program(texts, es):
    mt = texts[MAT]
    parts = [tier_defines(mt, es)]
    for sig in ("mat3 CotangentFrame(", "highp vec3 MaterialUnit(", "mat3 MaterialFrame(",
                "highp vec2 OffsetMapUV("):
        parts.append(block(mt, sig, "material.inc"))
    return SHIM + "\n".join(to_cpp(p) for p in parts) + DRIVER


def build(cxx, td, src, name):
    s, exe = Path(td) / (name + ".cpp"), Path(td) / name
    s.write_text(src)
    r = subprocess.run([cxx, "-std=c++11", "-O1", "-w", "-ffp-contract=off", "-o", str(exe), str(s), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr[-2000:])
    return exe


def run(exe, cases):
    lines = [str(len(cases))]
    for c in cases:
        lines.append("%d %r %r %r" % (c["kind"], c["c"], c["mode"], c["scale"]))
        lines.append(" ".join(repr(x) for x in c["dpdx"] + c["dpdy"]))
        lines.append(" ".join(repr(x) for x in c["duvdx"] + c["duvdy"]))
        lines.append(" ".join(repr(x) for x in c["p"] + c["uv"]))
    r = subprocess.run([str(exe)], input="\n".join(lines) + "\n", capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise Fail("exited %d:\n%s" % (r.returncode, r.stderr[-800:]))
    out = []
    for line in r.stdout.strip().split("\n"):
        a = line.split()
        out.append({"uv": [float(a[0]), float(a[1])], "hex": (a[2], a[3]), "reads": int(a[4])})
    return out


# ------------------------------------------------------------- geometry

def add(a, b): return [x + y for x, y in zip(a, b)]
def sub(a, b): return [x - y for x, y in zip(a, b)]
def mul(a, s): return [x * s for x in a]
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def unit(a): return mul(a, 1.0 / math.sqrt(dot(a, a)))


def height(kind, c, u, v):
    if kind == 0:
        return c
    u, v = u - math.floor(u), v - math.floor(v)
    if kind == 1:
        row = math.floor(v * 4)
        bu = u * 2 + (int(row) % 2) * 0.5
        fu, fv = bu - math.floor(bu), v * 4 - row
        e = min(min(fu, 1 - fu) * 2, min(fv, 1 - fv) * 4)
        return 0.2 if e < 0.1 else min(1.0, 0.2 + (e - 0.1) * 8)
    return 0.5 + 0.5 * math.sin(2 * math.pi * u) * math.cos(2 * math.pi * v)


def surface(rng, grazing=None):
    """A planar face seen from the eye at the origin: a texel at p, the
    texture's axes tu, tv in the plane (world units per texture repeat), and
    the screen derivatives the rasteriser would give."""
    n = unit([rng.uniform(-1, 1) for _ in range(3)])
    a = unit(cross(n, [0.3, 0.9, 0.2] if abs(n[1]) < 0.9 else [1, 0, 0]))
    b = cross(n, a)
    size = rng.choice([64.0, 128.0, 256.0])
    stretch = rng.choice([1.0, 1.0, 1.5])
    tu, tv = mul(a, size), mul(b, size * stretch)
    if grazing is None:
        cosv = rng.uniform(0.15, 1.0)
    else:
        cosv = grazing
    # the eye looks along -d at the texel; d makes angle acos(cosv) with n
    side = unit(add(mul(a, rng.uniform(-1, 1)), mul(b, rng.uniform(-1, 1))))
    d = add(mul(n, cosv), mul(side, math.sqrt(max(0.0, 1 - cosv * cosv))))
    dist = rng.uniform(40, 600)
    p = mul(d, -dist)                     # texel position, eye at origin
    # screen axes perpendicular to the view, a pixel ~ dist/800 across
    sx = unit(cross(d, [0, 0, 1] if abs(d[2]) < 0.9 else [1, 0, 0]))
    sy = cross(d, sx)
    pix = dist / 800.0
    # step a pixel along the screen axis and slide back onto the plane
    def onplane(s):
        r = unit(add(mul(d, -1), mul(s, pix / dist)))
        t = dot(p, n) / dot(r, n)
        return sub(mul(r, t), p)
    dpdx, dpdy = onplane(sx), onplane(sy)
    # uv derivatives from the texture axes: u = dot(x, tu)/|tu|^2
    duv = lambda dp: [dot(dp, tu) / dot(tu, tu), dot(dp, tv) / dot(tv, tv)]
    return {"p": p, "n": n, "tu": tu, "tv": tv, "dpdx": dpdx, "dpdy": dpdy,
            "duvdx": duv(dpdx), "duvdy": duv(dpdy), "cosv": cosv}


def tangent_view(s):
    """V in the max-normalised gradient frame: what the shader's projection
    must come to, derived from the texture axes rather than derivatives."""
    gu = mul(s["tu"], 1.0 / dot(s["tu"], s["tu"]))   # gradient of u
    gv = mul(s["tv"], 1.0 / dot(s["tv"], s["tv"]))
    k = 1.0 / max(math.sqrt(dot(gu, gu)), math.sqrt(dot(gv, gv)))
    V = unit(mul(s["p"], -1))
    return [dot(V, gu) * k, dot(V, gv) * k, abs(dot(V, s["n"]))]


def case(s, kind, c, mode, scale, uv):
    return dict(kind=kind, c=c, mode=mode, scale=scale, p=s["p"], dpdx=s["dpdx"], dpdy=s["dpdy"],
                duvdx=s["duvdx"], duvdy=s["duvdy"], uv=uv)


def fte_offset(kind, c, uv, Vt, scale):
    """FTEQW's mode-1 loop, with the true-gradient sign and 1/3."""
    D = [-Vt[0] * scale, -Vt[1] * scale]
    t = add(uv, D)
    D = mul(D, 1 / 3)
    for _ in range(3):
        t = sub(t, mul(D, height(kind, c, t[0], t[1])))
    return t


def first_crossing(kind, c, uv, Vt, scale, n=20000):
    D = [-Vt[0] * scale, -Vt[1] * scale]
    for i in range(n + 1):
        d = i / n
        if 1 - d <= height(kind, c, uv[0] + D[0] * d, uv[1] + D[1] * d):
            return d
    return 1.0


# ------------------------------------------------------------- checks

def check_shader(cxx, td, texts):
    for es in (False, True):
        tier = "ES" if es else "desktop"
        defs = tier_defines(texts[MAT], es)
        lin = int(re.search(r"OFFSETMAP_LINEAR\s+(\d+)", defs).group(1))
        ref = int(re.search(r"OFFSETMAP_REFINE\s+(\d+)", defs).group(1))
        exe = build(cxx, td, program(texts, es), "om_es" if es else "om")
        rng = random.Random(1304 + es)
        cases, meta = [], []
        for i in range(400):
            s = surface(rng)
            uv = [rng.uniform(-3, 3), rng.uniform(-3, 3)]
            scale = rng.choice([0.02, 0.04, 0.08])
            for mode in (1.0, 2.0):
                cases.append(case(s, 0, 1.0, mode, scale, uv)); meta.append(("still", s, mode, scale, uv, None))
                c = rng.choice([0.0, 0.25, 0.5, 0.75])
                cases.append(case(s, 0, c, mode, scale, uv)); meta.append(("level", s, mode, scale, uv, c))
                for kind in (1, 2):
                    cases.append(case(s, kind, 0.0, mode, scale, uv)); meta.append(("field", s, mode, scale, uv, kind))
        out = run(exe, cases)
        for (what, s, mode, scale, uv, x), o, cs in zip(meta, out, cases):
            name = "%s %s mode %d" % (tier, what, mode)
            if o["reads"] >= 1000:
                raise Fail("%s: a height read took the offset coordinate's gradient, not the surface's" % name)
            want_reads = 3 if mode == 1 else lin + ref
            if o["reads"] != want_reads:
                raise Fail("%s: %d height reads, want %d" % (name, o["reads"], want_reads))
            Vt = tangent_view(s)
            tol = 2e-4 * scale + 1e-6
            if what == "still":
                if [float.fromhex(h) for h in o["hex"]] != [_f32(cs["uv"][0]), _f32(cs["uv"][1])]:
                    raise Fail("%s: a height of 1 moved %r to %r" % (name, uv, o["uv"]))
            elif what == "level":
                want = [uv[0] - Vt[0] * scale * (1 - x), uv[1] - Vt[1] * scale * (1 - x)]
                slack = tol if mode == 1 else tol + scale / (lin * 2 ** (ref + 1)) * 1.01
                if max(abs(a - b) for a, b in zip(o["uv"], want)) > slack:
                    raise Fail("%s: level %g at %r lands at %r, want %r" % (name, x, uv, o["uv"], want))
            elif mode == 1:
                want = fte_offset(x, 0.0, uv, Vt, scale)
                if max(abs(a - b) for a, b in zip(o["uv"], want)) > tol * 4:
                    raise Fail("%s field %d: %r -> %r, FTEQW's loop gives %r" % (name, x, uv, o["uv"], want))
            else:
                # The march's crossing is the first one, within its last step
                # bisected -- unless a feature thinner than a step slipped
                # between two samples, which a 1/lin march cannot see.
                # The march stops at the first of its own samples at or below
                # the field; the bisection then lands on a crossing inside
                # that last step, to within its final half-step.  (A feature
                # thinner than a step can slip between two samples: that is
                # the step count's limit, and FTEQW's.)
                D = [-Vt[0] * scale, -Vt[1] * scale]
                Dl = math.hypot(*D)
                if Dl < 1e-6:
                    continue
                got = math.hypot(o["uv"][0] - uv[0], o["uv"][1] - uv[1]) / Dl
                g = lambda d: (1 - d) - height(x, 0.0, uv[0] + D[0] * d, uv[1] + D[1] * d)
                first = next((i / lin for i in range(lin + 1) if g(i / lin) <= 0), 1.0)
                lo = max(first - 1.0 / lin, 0.0)
                n = 2000
                grid = [lo + (first - lo) * i / n for i in range(n + 1)]
                xs = [a for a, b in zip(grid, grid[1:]) if (g(a) > 0) != (g(b) > 0)] or [first]
                near = min(abs(got - c) for c in xs)
                if near > 1.0 / (lin * 2 ** (ref + 1)) + 2e-3:
                    raise Fail("%s field %d: relief depth %g; its march brackets [%g, %g], whose crossings are %r"
                               % (name, x, got, lo, first, xs[:4]))
        # physics: near-normal view of a sunken plane, the true crossing
        rng = random.Random(77 + es)
        cases, meta = [], []
        for i in range(60):
            s = surface(rng, grazing=rng.uniform(0.97, 0.995))
            uv = [rng.uniform(0, 1), rng.uniform(0, 1)]
            for mode in (1.0, 2.0):
                cases.append(case(s, 0, 0.5, mode, 0.04, uv)); meta.append((s, uv, mode))
        for (s, uv, mode), o in zip(meta, run(exe, cases)):
            # the eye ray continued 0.5 * 0.04 texture repeats' worth below the
            # face, in world units of the u axis, mapped back to uv
            V = unit(mul(s["p"], -1))
            depth = 0.5 * 0.04 * math.sqrt(dot(s["tu"], s["tu"]))
            hit = add(s["p"], mul(V, -depth / abs(dot(V, s["n"]))))
            off = sub(hit, s["p"])
            true = [uv[0] + dot(off, s["tu"]) / dot(s["tu"], s["tu"]),
                    uv[1] + dot(off, s["tv"]) / dot(s["tv"], s["tv"])]
            moved, want = sub(o["uv"], uv), sub(true, uv)
            if dot(moved, want) <= 0 or abs(math.hypot(*moved) - math.hypot(*want)) > 0.12 * math.hypot(*want) + 1e-5:
                raise Fail("%s physics mode %d: the read moved %r; the eye ray meets the sunken plane %r away"
                           % (tier, mode, moved, want))


def check_tiers(texts):
    cost = []
    for es in (False, True):
        d = tier_defines(texts[MAT], es)
        cost.append(int(re.search(r"OFFSETMAP_LINEAR\s+(\d+)", d).group(1)) +
                    int(re.search(r"OFFSETMAP_REFINE\s+(\d+)", d).group(1)))
    if not cost[1] < cost[0]:
        raise Fail("material.inc: the ES tier's relief must take fewer reads than desktop's (%d vs %d)"
                   % (cost[1], cost[0]))


def _f32(x):
    import struct
    return struct.unpack("f", struct.pack("f", x))[0]


PLUMB = r"""
#include <stdio.h>
#include <math.h>
typedef int qboolean;
typedef struct { const char *name; const char *string; int flags; float value; int integer; } cvar_t;
qboolean gl_materialmaps_present;
cvar_t r_materialmaps, r_offsetmapping, r_offsetmapping_scale;
%s
int main (void)
{
    int present, maps;
    float v, scale, out[2];
    while (scanf ("%%d %%d %%f %%f", &present, &maps, &v, &scale) == 4)
    {
        gl_materialmaps_present = present;
        r_materialmaps.integer = maps;
        r_offsetmapping.value = v;
        r_offsetmapping.integer = isnan (v) ? 0 : (int) v;
        r_offsetmapping_scale.value = scale;
        out[0] = out[1] = -99;
        GL_OffsetMapParams (out);
        printf ("%%g %%g\n", out[0], out[1]);
    }
    return 0;
}
"""


def check_plumbing(cc, td, texts):
    fn = block(strip_comments(texts[RSURF]), "void GL_OffsetMapParams (float *out)", RSURF)
    src = Path(td) / "plumb.c"
    exe = Path(td) / "plumb"
    src.write_text(PLUMB % fn)
    r = subprocess.run([cc, "-std=gnu11", "-O1", "-w", "-o", str(exe), str(src), "-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("GL_OffsetMapParams does not build:\n" + r.stderr[-1500:])
    rows = []
    for present in (0, 1):
        for maps in (0, 1):
            for v in (0.0, 0.5, 1.0, 1.9, 2.0, 2.5, 3.0, 9.0, -1.0, float("nan"), 1e30):
                rows.append((present, maps, v, 0.04))
    rows.append((1, 1, 1.0, -0.07))
    inp = "\n".join("%d %d %s %r" % (p, m, "nan" if math.isnan(v) else repr(v), s) for p, m, v, s in rows) + "\n"
    r = subprocess.run([str(exe)], input=inp, capture_output=True, text=True, timeout=30)
    if r.returncode:
        raise Fail("GL_OffsetMapParams crashed")
    for (p, m, v, s), line in zip(rows, r.stdout.split("\n")):
        mode, scale = map(float, line.split())
        want = 0.0 if not (p and m) or not v >= 1 else (2.0 if v >= 2 else 1.0)
        if mode != want or abs(scale - s) > 1e-7:
            raise Fail("GL_OffsetMapParams(present %d, r_materialmaps %d, r_offsetmapping %r) = (%g, %g), want "
                       "(%g, %g)" % (p, m, v, mode, scale, want, s))


def check_pins(texts):
    errors = []
    rmain, rmisc = texts[RMAIN], texts[RMISC]
    for name, dflt in (("r_offsetmapping", "0"), ("r_offsetmapping_scale", "0.04")):
        if not re.search(r'cvar_t\s+%s = \{"%s", "%s", CVAR_ARCHIVE\};' % (name, name, re.escape(dflt)), rmain):
            errors.append('%s must be {"%s", "%s", CVAR_ARCHIVE} in gl_rmain.c' % (name, name, dflt))
        if "Cvar_RegisterVariable (&%s);" % name not in block(rmisc, "void R_Init (void)", RMISC):
            errors.append("R_Init must register %s" % name)
    wf = block(strip_comments(rmain), "static void R_SetupWorldFrame (void)", RMAIN)
    if not re.search(r"GL_OffsetMapParams \(om\);\s*R_SetWorldOffsetMap \(om\[0\], om\[1\]\);", wf):
        errors.append("R_SetupWorldFrame must pass GL_OffsetMapParams to R_SetWorldOffsetMap")
    sw = block(strip_comments(texts[UNIC]), "void R_SetWorldOffsetMap (float mode, float scale)", UNIC)
    if "RU_Set4 (worldframe.offsetmap, mode, scale, 0.0f, 0.0f);" not in sw:
        errors.append("R_SetWorldOffsetMap must write the frame record's offsetmap")
    if not re.search(r"highp vec4 u_wfoffsetmap;", texts[WORLD]) or \
            not re.search(r"#define u_offsetmap\s+u_wfoffsetmap\.xy\n", texts[WORLD]):
        errors.append("world.inc: WorldFrag needs u_wfoffsetmap, aliased as u_offsetmap")
    if not re.search(r"float\s+offsetmap\[4\];", texts[UNIH]):
        errors.append("r_worldfrag_t needs offsetmap[4]")
    for f, uv, fuv in ((FRAG, "uv", "suv"), (OPAQUE, "tc", "stc")):
        t = strip_comments(texts[f])
        main = block(t, "void main() {", f)
        pat = (r"highp vec2 %s = %s;\s*if \(u_offsetmap\.x > 0\.0\) %s = OffsetMapUV\(u_texture3, %s, v_eyepos, "
               r"u_offsetmap\.x, u_offsetmap\.y\);" % (fuv, uv, uv, uv))
        m = re.search(pat, main)
        if not m:
            errors.append("%s: the offset coordinate must replace %s, gated on u_offsetmap.x, with %s kept"
                          % (f, uv, fuv))
            continue
        first = main.find("texture(u_texture0")
        if first >= 0 and first < m.start():
            errors.append("%s: the diffuse is read before the offset" % f)
        if "texture(u_texture0, %s" % uv not in main[m.end():]:
            errors.append("%s: the diffuse must be read at the offset coordinate" % f)
        if re.search(r"texture\(u_texture2, %s\)" % uv, main) is None:
            errors.append("%s: the fullbright mask must follow the offset" % f)
        # MaterialShadeLt with the deluxemap's direction (#1304 L3), or MaterialShade
        calls = re.findall(r"MaterialShade(?:Lt)?\(u_texture3, u_texture4, (\w+), (\w+),", main)
        if not calls or any(c != (uv, fuv) for c in calls):
            errors.append("%s: MaterialShade must read at %s and take its frame at %s" % (f, uv, fuv))
        if "RtMaterialAt(u_texture3, u_texture4, %s, %s, v_eyepos," % (uv, fuv) not in main:
            errors.append("%s: RtMaterialAt must read at %s and take its frame at %s" % (f, uv, fuv))
        if re.search(r"lmc?\s*=[^;]*\b%s\b" % uv, main) or re.search(r"lmuv\s*=[^;]*\b%s\b" % uv, main):
            errors.append("%s: the lightmap must not follow the offset" % f)
    mt = strip_comments(texts[MAT])
    # MaterialShade is MaterialShadeLt with the fixed direction (#1304 L3)
    ms = block(mt, "highp vec4 MaterialShade(", MAT)
    mlt = block(mt, "highp vec4 MaterialShadeLt(", MAT)
    if "MaterialFrame(p, fuv)" not in mlt or "MaterialShadeLt(normtex, surfaceTex, uv, fuv, p," not in ms:
        errors.append("material.inc: MaterialShade must take its frame from fuv")
    at = block(strip_comments(texts[DLIGHT]), "RtMaterial RtMaterialAt(", DLIGHT)
    if "m.TBN = MaterialFrame(p, fuv);" not in at or "MaterialSample(normtex, surfaceTex, uv, params)" not in at:
        errors.append("world_dlight.inc: RtMaterialAt must read at uv and take its frame from fuv")
    menu = texts[MENU]
    if not re.search(r'\{"Parallax", &r_offsetmapping, "[^"]+"\}', menu) or \
            not re.search(r"case ADV_PARALLAX: value = parallax\[CLAMP \(0, var->integer, 2\)\]; break;", menu) or \
            not re.search(r'parallax\[\] = \{"Off", "Offset", "Relief"\};', menu):
        errors.append("menu.c: Advanced Graphics needs a Parallax row over r_offsetmapping, Off/Offset/Relief")
    if not re.search(r"case ADV_SHADOWS:\s*case ADV_PARALLAX:\s*Cvar_SetValueQuick \(var, \(CLAMP \(0, var->integer, 2\) "
                     r"\+ dir \+ 3\) % 3\);", menu):
        errors.append("menu.c: the Parallax row must step through three modes")
    u = texts[USAGE]
    for need in ("r_offsetmapping", "r_offsetmapping_scale"):
        if need not in u:
            errors.append("USAGE.md must document %s" % need)
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    (MAT, "sign: FTEQW's frame sign", "highp vec2 D = -V.xy * scale;", "highp vec2 D = V.xy * scale;"),
    (MAT, "divides by V.z", "highp vec2 D = -V.xy * scale;", "highp vec2 D = -V.xy / max(V.z, 0.1) * scale;"),
    (MAT, "scale dropped", "highp vec2 D = -V.xy * scale;", "highp vec2 D = -V.xy;"),
    (MAT, "view from the texel", "highp vec3 V = MaterialUnit(-p) * MaterialFrame(p, uv);",
     "highp vec3 V = MaterialUnit(p) * MaterialFrame(p, uv);"),
    (MAT, "implicit gradient", "    highp vec2 dx = dFdx(uv);\n", "    highp vec2 dx = dFdx(uv) * 2.0;\n"),
    (MAT, "mode 1: FTEQW's 0.333", "highp vec2 D3 = D * (1.0 / 3.0);", "highp vec2 D3 = D * 0.333;"),
    (MAT, "mode 1: two pull-backs", "    k -= textureGrad(normtex, uv + D3 * k, dx, dy).a;\n    return",
     "    return"),
    (MAT, "mode 1: height inverted", "    highp float k = 3.0;", "    highp float k = 0.0;"),
    (MAT, "relief: advances when level (FTEQW's step)",
     "z -= dz * (1.0 - step(z, textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a));",
     "z -= dz * step(textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a, z);"),
    (MAT, "relief: no bisection", "            f *= 0.5;\n", "            f *= 0.0;\n"),
    (MAT, "relief: bisects the wrong way",
     "z += f * (2.0 * step(z, textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a) - 1.0);",
     "z -= f * (2.0 * step(z, textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a) - 1.0);"),
    (MAT, "relief: not capped at the surface", "return uv + D * (1.0 - min(z, 1.0));", "return uv + D * (1.0 - z);"),
    (MAT, "relief: does not start mid-step", "        z += f;\n", ""),
    (MAT, "relief: mode 1 for everything", "    if (mode > 1.5) {", "    if (mode > 2.5) {"),
    (MAT, "ES: same steps as desktop", "#define OFFSETMAP_LINEAR 6\n#define OFFSETMAP_REFINE 3",
     "#define OFFSETMAP_LINEAR 10\n#define OFFSETMAP_REFINE 5"),
    (MAT, "frame from the offset coordinate", "MaterialFrame(p, fuv), p,", "MaterialFrame(p, uv), p,"),
    (DLIGHT, "rt frame from the offset coordinate", "m.TBN = MaterialFrame(p, fuv);", "m.TBN = MaterialFrame(p, uv);"),
    (FRAG, "stage: never on", "if (u_offsetmap.x > 0.0) uv = OffsetMapUV(", "if (u_offsetmap.x > 9.0) uv = OffsetMapUV("),
    (FRAG, "stage: frame on the offset coordinate", "MaterialShadeLt(u_texture3, u_texture4, uv, suv,",
     "MaterialShadeLt(u_texture3, u_texture4, uv, uv,"),
    (OPAQUE, "opaque: offset after the diffuse",
     "    highp vec2 stc = tc;\n    if (u_offsetmap.x > 0.0) tc = OffsetMapUV(u_texture3, tc, v_eyepos, u_offsetmap.x, u_offsetmap.y);\n    float lodbias = (u_softemu.w > 0.0) ? ((u_softemu.y > 0.0) ? -1.0 : -0.5) : 0.0;\n    vec4 tex = texture(u_texture0, tc, lodbias);\n",
     "    highp vec2 stc = tc;\n    float lodbias = (u_softemu.w > 0.0) ? ((u_softemu.y > 0.0) ? -1.0 : -0.5) : 0.0;\n    vec4 tex = texture(u_texture0, tc, lodbias);\n    if (u_offsetmap.x > 0.0) tc = OffsetMapUV(u_texture3, tc, v_eyepos, u_offsetmap.x, u_offsetmap.y);\n"),
    (OPAQUE, "opaque: rt frame on the offset", "RtMaterialAt(u_texture3, u_texture4, tc, stc, v_eyepos,",
     "RtMaterialAt(u_texture3, u_texture4, tc, tc, v_eyepos,"),
    (RSURF, "plumbing: on without material maps",
     "if (!gl_materialmaps_present || !r_materialmaps.integer || !(v >= 1.0f))", "if (!(v >= 1.0f))"),
    (RSURF, "plumbing: no ceiling", "out[0] = (v >= 2.0f) ? 2.0f : 1.0f;", "out[0] = floorf (v);"),
    (RSURF, "plumbing: NaN on", "!(v >= 1.0f))", "v < 1.0f)"),
    (RSURF, "plumbing: scale dropped", "out[1] = r_offsetmapping_scale.value;", "out[1] = 0.04f;"),
    (RMAIN, "cvar: on by default", 'cvar_t	r_offsetmapping = {"r_offsetmapping", "0", CVAR_ARCHIVE};',
     'cvar_t	r_offsetmapping = {"r_offsetmapping", "1", CVAR_ARCHIVE};'),
    (RMAIN, "frame: never set", "		R_SetWorldOffsetMap (om[0], om[1]);\n", ""),
    (RMISC, "cvar: not registered", "	Cvar_RegisterVariable (&r_offsetmapping_scale);\n", ""),
    (UNIC, "setter: writes nothing", "RU_Set4 (worldframe.offsetmap, mode, scale, 0.0f, 0.0f);",
     "RU_Set4 (worldframe.offsetmap, 0.0f, scale, 0.0f, 0.0f);"),
    (MENU, "menu: two states", "	case ADV_SHADOWS:\n	case ADV_PARALLAX:\n", "	case ADV_SHADOWS:\n"),
]


def run_all(cc, cxx, td, texts):
    check_pins(texts)
    check_tiers(texts)
    check_plumbing(cc, td, texts)
    check_shader(cxx, td, texts)


def main():
    cxx = shutil.which("g++") or shutil.which("c++") or shutil.which("clang++")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cxx or not cc:
        sys.exit("FAIL: needs a C and a C++ compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        try:
            run_all(cc, cxx, td, base)
        except Fail as f:
            sys.exit("FAIL: offset mapping (#1304 M1):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            texts = dict(base)
            texts[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, cxx, td, texts)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS offset mapping (#1304 M1): OffsetMapUV holds still on a flat height, lands exactly on a level "
          "one, matches FTEQW's loop and the ray's first crossing on both tiers, shifts the way the eye ray "
          "goes; GL_OffsetMapParams gates and clamps; the stages and the menu are pinned; %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
