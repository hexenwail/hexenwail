#!/usr/bin/env python3
"""The sun's cascaded shadow maps under r_rtworld (GitHub #158 slice 4, #198).

light.exe added _sunlight * ((1 - s) + s cos) to a luxel whose ray toward the
sun reached a sky face.  Under r_rtworld that ray becomes a lookup into one of
up to four depth maps drawn along the sun's direction, each covering the view
out to a split distance (docs/design/realtime-lighting.md, section 7.2).  What
is run here, not read:

  basis    SUN_Basis, lifted: u, v and L orthonormal, u x v = -L (the cube
           faces' handedness, so the same face is pushed), for any L
           including straight down
  cascade  SUN_Cascade, lifted: every point of the view out to the cascade's
           reach lands inside the map; the depth the shadow pass writes
           (sshadow_vert / sshadow_frag's length, through the squeeze) is the
           depth the receiver compares, and lies between 0 and SUN_OPEN for
           the whole map; the centre sits on the texel grid, so the shadow
           does not swim, and only moves when the eye crosses a snap step
  split    SUN_Split, lifted: increasing, ending at the far distance, between
           the uniform and the logarithmic split
  runs     SUN_BuildRuns, lifted: exactly the casters whose extent meets the
           cascade's square, contiguous indices merged, against an oracle
  sun      R_RTLights_Sun, lifted: the map's sun or the r_rtsun override,
           scaled as every light is (rangescale, lightstyle 0), and nothing
           without r_rtworld, without a sun, or with light <= 0
  shader   SunTerm and SunShadow from world_dlight.inc, run as C++ through a
           GLSL shim: the angle term and back-face cut against an oracle; the
           cascade picked by view depth; the lookup moved along the normal by
           the texel width; the reference depth biased nearer
  pins     the sky-opened draw (cleared dark, sky faces at SUN_OPEN with
           GL_ALWAYS, casters GL_LESS); the frame's binding of SUNSHADOW_TMU;
           ClusteredDlight seeds the static sum with the sun; the cvars; the
           extended.yml step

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
SH = "engine/h2shared/gl_shadow.c"
SHH = "engine/h2shared/gl_shadow.h"
RT = "engine/h2shared/gl_rtlights.c"
HDR = "engine/h2shared/r_rtlights.h"
DLIGHT = "engine/shaders/world_dlight.inc"
EXT = ".github/workflows/extended.yml"
FILES = [SH, SHH, RT, HDR, DLIGHT, EXT]


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text()


def c_function(text, header):
    i = text.find(header + "\n{")
    if i < 0:
        raise Fail("no `%s`" % header)
    j = text.find("\n}\n", i)
    return text[i:j + 3]


def glsl_function(text, sig):
    i = text.find("\n" + sig)
    if i < 0:
        raise Fail("world_dlight.inc: no `%s`" % sig)
    o = text.index("{", i)
    depth = 0
    for k in range(o, len(text)):
        depth += text[k] == "{"
        depth -= text[k] == "}"
        if depth == 0:
            return text[i + 1:k + 1]
    raise Fail("unbalanced " + sig)


def define(text, name):
    m = re.search(r"#define %s\s+(\S(?:[^\n/]|/(?![*/]))*)" % name, text)
    if not m:
        raise Fail("no #define %s" % name)
    return "#define %s %s\n" % (name, m.group(1).strip())


def build_run(cc, td, name, prog, stdin="", lang="c"):
    src, exe = Path(td) / (name + (".cpp" if lang == "c++" else ".c")), Path(td) / name
    src.write_text(prog)
    std = "-std=c++11" if lang == "c++" else "-std=gnu99"
    opt = ["-O2", "-ffast-math"] if name == "sun" else ["-O1"]
    r = subprocess.run([cc, std, *opt, "-w", "-o", str(exe), str(src), "-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build (%s):\n%s" % (name, r.stderr[-1500:]))
    r = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise Fail("%s exited %d:\n%s" % (name, r.returncode, r.stderr[-800:]))
    return r.stdout


# ------------------------------------------------------------- the geometry

GEO_PRE = r"""
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
typedef int qboolean; enum { false, true };
typedef int GLsizei;
#define q_min(a,b) ((a) < (b) ? (a) : (b))
#define q_max(a,b) ((a) > (b) ? (a) : (b))
typedef struct { int vbo_firstindex, vbo_numtris; } msurface_t;
typedef struct { msurface_t *surfaces; } qmodel_t;
static int		*sun_list;
static float		*sun_uv;
static int		sun_nlist;
static GLsizei		*sun_counts;
static const void	**sun_offsets;
static qmodel_t		*sun_model;
"""

GEO_MAIN = r"""
static msurface_t surfs[256];
static qmodel_t world = { surfs };
static int list[256], counts[256];
static float uv[1024];
static const void *offs[256];
int main (void)
{
	char op[8];
	sun_list = list; sun_uv = uv; sun_counts = counts; sun_offsets = offs; sun_model = &world;
	while (scanf ("%7s", op) == 1)
	{
		if (!strcmp (op, "B"))
		{
			float L[3], u[3], v[3];
			scanf ("%f %f %f", &L[0], &L[1], &L[2]);
			SUN_Basis (L, u, v);
			printf ("%.9g %.9g %.9g %.9g %.9g %.9g\n", u[0], u[1], u[2], v[0], v[1], v[2]);
		}
		else if (!strcmp (op, "C"))
		{
			float L[3], eye[3], tx, ty, f, dmin, dmax, model[16], vp[16], tex[16], kz, key[4], texel;
			int res, i;
			scanf ("%f %f %f %f %f %f %f %f %f %f %f %d", &L[0], &L[1], &L[2], &eye[0], &eye[1], &eye[2],
			       &tx, &ty, &f, &dmin, &dmax, &res);
			texel = SUN_Cascade (L, eye, tx, ty, f, dmin, dmax, res, model, vp, tex, &kz, key);
			printf ("%.9g %.9g", texel, kz);
			for (i = 0; i < 16; i++) printf (" %.9g", model[i]);
			for (i = 0; i < 16; i++) printf (" %.9g", vp[i]);
			for (i = 0; i < 16; i++) printf (" %.9g", tex[i]);
			for (i = 0; i < 4; i++) printf (" %.9g", key[i]);
			printf ("\n");
		}
		else if (!strcmp (op, "S"))
		{
			int i, n;
			float far;
			scanf ("%d %f", &n, &far);
			for (i = 0; i < n; i++) printf ("%.9g ", SUN_Split (i, n, far));
			printf ("\n");
		}
		else if (!strcmp (op, "R"))
		{
			float cu, cv, R;
			int i, n, k;
			scanf ("%d", &sun_nlist);
			for (i = 0; i < sun_nlist; i++)
			{
				scanf ("%d %d %d %f %f %f %f", &list[i], &surfs[i].vbo_firstindex, &surfs[i].vbo_numtris,
				       &uv[i * 4], &uv[i * 4 + 1], &uv[i * 4 + 2], &uv[i * 4 + 3]);
			}
			scanf ("%f %f %f", &cu, &cv, &R);
			n = SUN_BuildRuns (cu, cv, R);
			printf ("%d", n);
			for (k = 0; k < n; k++)
				printf (" %ld:%d", (long)((intptr_t)offs[k] / (intptr_t)sizeof(unsigned int)), counts[k]);
			printf ("\n");
		}
	}
	return 0;
}
"""


def unit(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def mul4(m, p):
    """Column-major m (m[col * 4 + row]) times (p, 1)."""
    return [m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r] for r in range(4)]


def check_geometry(cc, td):
    sh, shh = TEXTS[SH], TEXTS[SHH]
    prog = (GEO_PRE + "".join(define(sh, n) for n in ("SUN_SQUEEZE", "SUN_Z0", "SUN_LAMBDA", "SUN_NEAR")) +
            c_function(sh, "static void SUN_Basis (const float L[3], float u[3], float v[3])") +
            c_function(sh, "static float SUN_Cascade (const float L[3], const float eye[3], float tx, float ty, "
                           "float f,\n\t\t\t  float dmin, float dmax, int res,\n\t\t\t  float model[16], "
                           "float vp[16], float tex[16], float *kz, float key[4])") +
            c_function(sh, "static float SUN_Split (int i, int n, float farz)") +
            c_function(sh, "static int SUN_BuildRuns (float cu, float cv, float R)") + GEO_MAIN)
    near = float(define(sh, "SUN_NEAR").split()[2].rstrip("f"))
    sun_open = float(define(sh, "SUN_OPEN").split()[2].rstrip("f"))
    rnd = random.Random(198)
    errors = []

    # basis
    dirs = [[0, 0, -1], [0, 0, 1], [0.01, 0, -1], [1, 0, 0], [0.3, -0.4, -0.86]]
    dirs += [unit([rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-1, 1)]) for _ in range(40)]
    dirs = [unit(d) for d in dirs]
    out = build_run(cc, td, "geo", prog, "".join("B %r %r %r\n" % tuple(d) for d in dirs)).split("\n")
    for d, line in zip(dirs, out):
        x = list(map(float, line.split()))
        u, v = x[:3], x[3:]
        if not all(math.isfinite(c) for c in x):
            errors.append("basis L=%s: not finite: %s" % (d, x))
            continue
        for name, val, want in (("|u|", dot(u, u), 1), ("|v|", dot(v, v), 1), ("u.v", dot(u, v), 0),
                                ("u.L", dot(u, d), 0), ("v.L", dot(v, d), 0)):
            if abs(val - want) > 1e-4:
                errors.append("basis L=%s: %s = %g, want %g" % (d, name, val, want))
        if max(abs(a + b) for a, b in zip(cross(u, v), d)) > 1e-4:
            errors.append("basis L=%s: u x v must be -L (the cube faces' handedness)" % d)

    # cascades
    cases = []
    for _ in range(60):
        L = unit([rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-1, -0.05)])
        eye = [rnd.uniform(-3000, 3000) for _ in range(3)]
        tx, ty = math.tan(math.radians(rnd.uniform(30, 65))), math.tan(math.radians(rnd.uniform(25, 55)))
        f = rnd.uniform(40, 9000)
        span = rnd.choice([2000.0, 9000.0, 113512.0])
        dmin = dot(eye, L) - rnd.uniform(0, span)
        dmax = dmin + span
        res = rnd.choice([256, 1024, 4096])
        cases.append((L, eye, tx, ty, f, dmin, dmax, res))
    stdin = "".join("C %r %r %r %r %r %r %r %r %r %r %r %d\n" % (*c[0], *c[1], *c[2:7], c[7]) for c in cases)
    rows = build_run(cc, td, "geo", prog, stdin).split("\n")
    for (L, eye, tx, ty, f, dmin, dmax, res), line in zip(cases, rows):
        x = list(map(float, line.split()))
        texel, kz, model, vp, tex, key = x[0], x[1], x[2:18], x[18:34], x[34:50], x[50:54]
        reach = f * math.sqrt(1 + tx * tx + ty * ty)
        if abs(texel - 2 * key[2] / res) > 1e-3 * texel:
            errors.append("cascade: texel %g is not the square's width over %d" % (texel, res))
        if key[2] < reach:
            errors.append("cascade: half-width %g short of the view's reach %g" % (key[2], reach))
        for k in (0, 1):
            g = key[k] / texel
            if abs(g - round(g)) > 1e-2:
                errors.append("cascade: centre %g is off the texel grid (%g texels)" % (key[k], g))
        bad = 0
        for _ in range(60):
            d = unit([rnd.gauss(0, 1) for _ in range(3)])
            p = [e + di * reach * rnd.random() ** (1 / 3) for e, di in zip(eye, d)]
            # keep p inside the world's extent along L
            a = dot(p, L)
            if not (dmin <= a <= dmax):
                continue
            s, t, dep, _ = mul4(tex, p)
            if not (0.0 <= s <= 1.0 and 0.0 <= t <= 1.0):
                bad += 1
                errors.append("cascade: view point %s maps outside the map (%g, %g)" % (p, s, t))
            if not (0.0 < dep < sun_open):
                errors.append("cascade: depth %g outside (0, SUN_OPEN) for a point of the world" % dep)
            lrel = mul4(model, p)[:3]
            clip = mul4(vp, lrel)
            if abs(clip[0] - (2 * s - 1)) > 2e-3 or abs(clip[1] - (2 * t - 1)) > 2e-3:
                errors.append("cascade: the pass draws %s at (%g, %g), the receiver looks at (%g, %g)"
                              % (p, clip[0], clip[1], 2 * s - 1, 2 * t - 1))
            written = math.sqrt(sum(c * c for c in lrel)) * kz
            if abs(written - dep) > 5e-6:
                errors.append("cascade: the pass writes depth %.8f, the receiver compares %.8f" % (written, dep))
            if bad or len(errors) > 12:
                break
        # nearer the sun, nearer depth
        p0 = eye
        p1 = [e + 10 * l for e, l in zip(eye, L)]
        if not mul4(tex, p0)[2] < mul4(tex, p1)[2]:
            errors.append("cascade: depth must grow along the light")
        # the snap: a move within one step keeps the key, the next step moves it
        if len(errors) > 12:
            break
    # snap stability, one case run as a walk
    L = unit([0.3, -0.2, -0.9])
    walk = []
    for k in range(80):
        eye = [k * 3.7, k * -1.3, 40.0]
        walk.append((L, eye, 1.0, 0.75, 1500.0, -9000.0, 9000.0, 1024))
    stdin = "".join("C %r %r %r %r %r %r %r %r %r %r %r %d\n" % (*c[0], *c[1], *c[2:7], c[7]) for c in walk)
    keys = [tuple(map(float, l.split()))[50:54] for l in build_run(cc, td, "geo", prog, stdin).split("\n") if l]
    changes = sum(1 for a, b in zip(keys, keys[1:]) if a != b)
    if not 1 <= changes <= 12:
        errors.append("cascade: a 300-unit walk changed the cascade %d times; it must move in snap steps "
                      "(an eighth of the square), not every frame" % changes)
    if len({k[2] for k in keys}) != 1:
        errors.append("cascade: the square's size must not change as the eye moves")

    # splits
    for n, far in ((1, 4000.0), (3, 12000.0), (4, 30000.0), (4, 300.0)):
        s = list(map(float, build_run(cc, td, "geo", prog, "S %d %r\n" % (n, far)).split()))
        if len(s) != n or abs(s[-1] - far) > 1e-3 * far:
            errors.append("split: %d cascades to %g end at %s" % (n, far, s[-1:]))
        if any(b <= a for a, b in zip(s, s[1:])) or s[0] <= near:
            errors.append("split: %s must increase from past SUN_NEAR" % s)
        for i, v in enumerate(s):
            t = (i + 1) / n
            lg, un = near * (far / near) ** t, near + (far - near) * t
            if not (min(lg, un) - 1e-3 * far <= v <= max(lg, un) + 1e-3 * far):
                errors.append("split %d of %d: %g outside [log %g, uniform %g]" % (i, n, v, lg, un))

    # runs
    for trial in range(40):
        n = rnd.randint(0, 60)
        first, recs = 0, []
        for i in range(n):
            first += rnd.choice([0, 0, 3, 9])
            nt = rnd.randint(1, 4)
            lo_u, lo_v = rnd.uniform(-500, 500), rnd.uniform(-500, 500)
            recs.append((i, first, nt, lo_u, lo_u + rnd.uniform(0, 80), lo_v, lo_v + rnd.uniform(0, 80)))
            first += nt * 3
        cu, cv, R = rnd.uniform(-300, 300), rnd.uniform(-300, 300), rnd.uniform(20, 300)
        stdin = "R %d\n" % n + "".join("%d %d %d %r %r %r %r\n" % r for r in recs) + "%r %r %r\n" % (cu, cv, R)
        got = build_run(cc, td, "geo", prog, stdin).split()
        want = []
        for (_, fi, nt, u0, u1, v0, v1) in recs:
            if u1 < cu - R or u0 > cu + R or v1 < cv - R or v0 > cv + R:
                continue
            if want and want[-1][0] + want[-1][1] == fi:
                want[-1][1] += nt * 3
            else:
                want.append([fi, nt * 3])
        if got != [str(len(want))] + ["%d:%d" % tuple(w) for w in want]:
            errors.append("runs: got %s, want %d %s" % (" ".join(got), len(want), want))
            break
    if errors:
        raise Fail("geometry:\n  " + "\n  ".join(errors[:12]))


# ---------------------------------------------------------------- the sun

SUN_PRE = r"""
#include <stdio.h>
#include <string.h>
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef struct { const char *string; } cvar_t;
cvar_t r_rtsun;
static int shading;
int R_RTLights_Shading (void) { return shading; }
int d_lightstylevalue[256];
"""

SUN_MAIN = r"""
int main (void)
{
	char buf[128];
	float L[3], C[3], as;
	float distance, diagonal;
	while (scanf ("%f %f", &distance, &diagonal) == 2)
	{
		if (diagonal < 0)
			break;
		printf ("%g\n", SUN_Distance (distance, diagonal));
	}
	int n;
	while (scanf ("%d %d %d %f %f %f %f %f %f %f %f %d %127[^\n]", &shading, &rtl_world.flags,
		      &d_lightstylevalue[0], &rtl_world.sunlight, &rtl_world.sun_dir[0], &rtl_world.sun_dir[1],
		      &rtl_world.sun_dir[2], &rtl_world.sun_color[0], &rtl_world.sun_color[1],
		      &rtl_world.sun_color[2], &rtl_world.sun_anglescale, &n, buf) >= 12)
	{
		char *s = buf;
		while (*s == ' ') s++;
		r_rtsun.string = (n && strcmp (s, "-")) ? s : "";
		L[0] = L[1] = L[2] = C[0] = C[1] = C[2] = as = -9;
		n = R_RTLights_Sun (L, C, &as);
		printf ("%d %.6g %.6g %.6g %.6g %.6g %.6g %.6g\n", n, L[0], L[1], L[2], C[0], C[1], C[2], as);
		buf[0] = 0;
	}
	return 0;
}
"""


def check_sun(cc, td):
    rt, hdr = TEXTS[RT], TEXTS[HDR]
    rtw = re.search(r"typedef struct \{[^{}]*\} rtworld_t;", hdr)
    if not rtw:
        raise Fail("r_rtlights.h: no rtworld_t")
    mathlib = read("engine/h2shared/mathlib.h")
    finite_check = mathlib[mathlib.index("#define\tnanmask"):mathlib.index("int Q_isnan")]
    prog = (SUN_PRE + finite_check + define(hdr, "RTL_RANGESCALE") + define(hdr, "RTW_SUN") +
            define(TEXTS[SH], "SUN_NEAR") +
            c_function(TEXTS[SH], "static float SUN_Distance (float requested, float diagonal)") +
            define(hdr, "RTL_MAX_SUBMODELS") + rtw.group(0) +
            "\nstatic rtworld_t rtl_world;\n" +
            c_function(rt, "int R_RTLights_Sun (float tosun[3], float color[3], float *anglescale)") + SUN_MAIN)
    rs = float(define(hdr, "RTL_RANGESCALE").split()[2].rstrip("f"))
    # shading flags style light dir color anglescale override? override-string
    d = unit([0.3, -0.2, -0.9])
    cases = [
        (1, 1, 256, 600, d, (1, 0.9, 0.8), 0.5, None),
        (1, 1, 512, 600, d, (1, 1, 1), 1.0, None),        # style 0 brightened
        (0, 1, 256, 600, d, (1, 1, 1), 0.5, None),        # r_rtworld off
        (1, 0, 256, 600, d, (1, 1, 1), 0.5, None),        # no sun in the map
        (1, 1, 256, 0, d, (1, 1, 1), 0.5, None),          # light 0
        (1, 1, 256, -50, d, (1, 1, 1), 0.5, None),        # negative
        (1, 0, 256, 0, d, (1, 1, 1), 0.3, "90 -90 300"),  # override straight down, no map sun
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "0 0 200 255 128 0"),   # 0-255 colour
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30 200 0.5 0.25 1"),
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30"),     # too few: off
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "nan -30 200"),
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 inf 200"),
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30 inf"),
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30 200 1 nan 0"),
        (1, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30 1e30 1 1 1e20"),
        (0, 1, 256, 600, d, (1, 1, 1), 0.3, "45 -30 200"),  # override, r_rtworld off
    ]
    distances = [(0, 500, 500), (-1, 500, 500), (1, 500, 32), (125, 500, 125),
                 (0, 12, 32), (1e38, 500, 500), ("inf", 500, 500), ("nan", 500, 500)]
    stdin = "".join(f"{v} {d}\n" for v, d, _ in distances) + "0 -1\n"
    for sh, fl, sty, light, dd, col, a, ov in cases:
        stdin += "%d %d %d %r %r %r %r %r %r %r %r %d %s\n" % (sh, fl, sty, float(light), *dd, *col, a,
                                                              1 if ov else 0, ov or "-")
    rows = build_run(cc, td, "sun", prog, stdin).strip().split("\n")
    errors = []
    for (v, d, expected), line in zip(distances, rows):
        if float(line) != expected:
            errors.append(f"sun distance {v} on diagonal {d}: got {line}, want {expected}")
    rows = rows[len(distances):]
    if len(rows) != len(cases):
        raise Fail("incomplete sun output")
    for (sh, fl, sty, light, dd, col, a, ov), line in zip(cases, rows):
        got = list(map(float, line.split()))
        want_on, wdir, wcol, wl = 0, None, col, light
        if ov:
            parts = [float(x) for x in ov.split()]
            if len(parts) >= 3 and sh and all(map(math.isfinite, parts)):
                yaw, pitch = math.radians(parts[0]), math.radians(parts[1])
                wdir = [math.cos(yaw) * math.cos(pitch), math.sin(yaw) * math.cos(pitch), math.sin(pitch)]
                wl = parts[2]
                wcol = parts[3:6] if len(parts) >= 6 else [1, 1, 1]
                if max(wcol) > 1:
                    wcol = [c / 255 for c in wcol]
        elif sh and fl:
            wdir = dd
        if wdir is not None and wl > 0:
            want_on = int(all(abs(wl * rs * sty / 256 * c) <= 3.4028235e38 for c in wcol))
        if int(got[0]) != want_on:
            errors.append("sun %s/%s: on %d, want %d" % (line, ov, got[0], want_on))
            continue
        if not want_on:
            continue
        s = wl * rs * sty / 256
        for k in range(3):
            if abs(got[1 + k] + wdir[k]) > 1e-4:
                errors.append("sun %s: tosun %s is not minus the travel direction %s" % (ov, got[1:4], wdir))
                break
        for k in range(3):
            if abs(got[4 + k] - s * wcol[k]) > 1e-3 * max(1, s):
                errors.append("sun %s: colour %s, want %s" % (ov, got[4:7], [s * c for c in wcol]))
                break
        if abs(got[7] - a) > 1e-6:
            errors.append("sun %s: anglescale %g, want the map's %g" % (ov, got[7], a))
    if len(rows) != len(cases):
        errors.append("sun: %d results for %d cases" % (len(rows), len(cases)))
    if errors:
        raise Fail("sun:\n  " + "\n  ".join(errors))


# ------------------------------------------------------------- the shader

SHIM = r"""
#include <stdio.h>
#include <math.h>
#define highp
struct vec3 { float x, y, z; vec3 () {} explicit vec3 (float a) : x(a), y(a), z(a) {}
              vec3 (float a, float b, float c) : x(a), y(b), z(c) {} };
struct vec4 { float x, y, z, w; vec4 () {} vec4 (float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
              vec4 (vec3 a, float d) : x(a.x), y(a.y), z(a.z), w(d) {}
              vec3 xyz () const { return vec3 (x, y, z); }
              float operator[] (int i) const { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; } };
struct ivec3 { int x, y, z; };
struct mat4 { float m[16]; };
struct mat3 { float m[9]; mat3 () {} explicit mat3 (const mat4 &a) {
              for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) m[c * 3 + r] = a.m[c * 4 + r]; } };
static inline vec3 operator+ (vec3 a, vec3 b) { return vec3 (a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 operator- (vec3 a, vec3 b) { return vec3 (a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 operator- (vec3 a) { return vec3 (-a.x, -a.y, -a.z); }
static inline vec3 operator* (vec3 a, float s) { return vec3 (a.x * s, a.y * s, a.z * s); }
static inline vec3 operator* (float s, vec3 a) { return a * s; }
static inline float dot (vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline mat3 transpose (const mat3 &a) { mat3 t; for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++)
                                                 t.m[c * 3 + r] = a.m[r * 3 + c]; return t; }
static inline vec3 operator* (const mat3 &a, vec3 v) {
    return vec3 (a.m[0] * v.x + a.m[3] * v.y + a.m[6] * v.z, a.m[1] * v.x + a.m[4] * v.y + a.m[7] * v.z,
                 a.m[2] * v.x + a.m[5] * v.y + a.m[8] * v.z); }
static inline vec4 operator* (const mat4 &a, vec4 v) { float o[4];
    for (int r = 0; r < 4; r++) o[r] = a.m[r] * v.x + a.m[4 + r] * v.y + a.m[8 + r] * v.z + a.m[12 + r] * v.w;
    return vec4 (o[0], o[1], o[2], o[3]); }
struct sampler2DArrayShadow { int res; };
static sampler2DArrayShadow u_sunshadowmap;
static ivec3 textureSize (sampler2DArrayShadow s, int) { ivec3 r = { s.res, s.res, 4 }; return r; }
static int taps; static double tx_sum, ty_sum, tl, tref; static float tx_min, tx_max;
static float texture (sampler2DArrayShadow, vec4 q) {
    taps++; tx_sum += q.x; ty_sum += q.y; tl = q.z; tref = q.w;
    if (q.x < tx_min) tx_min = q.x; if (q.x > tx_max) tx_max = q.x;
    return 0.75f; }
static mat4 u_lightview, u_sunvp[4];
static vec4 u_sunsplit, u_sundir, u_suncolor, u_sunparams, u_suntexel;
static float shadow_stub = 1.0f; static vec3 seen_wp, seen_nw; static float seen_vd;
static vec3 DlShadowWorldPos (vec3 p) { return vec3 (p.x + 1000.0f, p.y, p.z); }
"""

SHADER_MAIN = r"""
static mat4 ident () { mat4 m = {}; m.m[0] = m.m[5] = m.m[10] = m.m[15] = 1.0f; return m; }
int main (void)
{
    char op[4];
    while (scanf ("%3s", op) == 1)
    {
        if (op[0] == 'T')
        {
            float r[9], n[3], p[3], d[3], c[4];
            for (int i = 0; i < 9; i++) scanf ("%f", &r[i]);
            scanf ("%f %f %f %f %f %f %f %f %f %f %f %f %f %f", &n[0], &n[1], &n[2], &p[0], &p[1], &p[2],
                   &d[0], &d[1], &d[2], &c[0], &c[1], &c[2], &c[3], &shadow_stub);
            u_lightview = ident ();
            for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++)
                u_lightview.m[col * 4 + row] = r[col * 3 + row];
            u_sundir = vec4 (d[0], d[1], d[2], 1.0f);
            u_suncolor = vec4 (c[0], c[1], c[2], c[3]);
            vec3 o = SunTerm (vec3 (p[0], p[1], p[2]), vec3 (n[0], n[1], n[2]));
            printf ("%.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g\n", o.x, o.y, o.z,
                    seen_wp.x, seen_wp.y, seen_wp.z, seen_nw.x, seen_nw.y, seen_nw.z, seen_vd);
        }
        else
        {
            float wp[3], nw[3], vd, sp[4], tex[4], par[3];
            int res;
            scanf ("%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %d", &wp[0], &wp[1], &wp[2],
                   &nw[0], &nw[1], &nw[2], &vd, &sp[0], &sp[1], &sp[2], &sp[3], &tex[0], &tex[1], &tex[2],
                   &tex[3], &par[0], &par[1], &par[2], &res, &res);
            u_sunsplit = vec4 (sp[0], sp[1], sp[2], sp[3]);
            u_suntexel = vec4 (tex[0], tex[1], tex[2], tex[3]);
            u_sunparams = vec4 (par[0], par[1], par[2], 0.0f);
            u_sunshadowmap.res = res;
            for (int c = 0; c < 4; c++) { u_sunvp[c] = ident (); u_sunvp[c].m[14] = 0.01f * (c + 1); }
            taps = 0; tx_sum = ty_sum = 0; tx_min = 1e30f; tx_max = -1e30f;
            float s = SunShadowReal (vec3 (wp[0], wp[1], wp[2]), vec3 (nw[0], nw[1], nw[2]), vd);
            printf ("%.7g %d %.7g %.7g %.7g %.7g %.7g\n", s, taps, tx_sum / taps, ty_sum / taps, tl, tref,
                    tx_max - tx_min);
        }
    }
    return 0;
}
"""


def check_shader(cxx, td):
    dl = TEXTS[DLIGHT]
    shadow = glsl_function(dl, "float SunShadow(")
    term = glsl_function(dl, "vec3 SunTerm(")

    def glsl(t):
        return re.sub(r"\.(xyz|rgb)\b", ".xyz()", t)
    real = glsl(shadow).replace("float SunShadow(", "float SunShadowReal(", 1)
    stub = ("static float SunShadow (vec3 wp, vec3 nw, float vd) "
            "{ seen_wp = wp; seen_nw = nw; seen_vd = vd; return shadow_stub; }\n")
    prog = SHIM + real + "\n" + stub + glsl(term) + "\n" + SHADER_MAIN
    rnd = random.Random(1158)
    errors = []

    # SunTerm
    cases = []
    for _ in range(400):
        ax = unit([rnd.gauss(0, 1) for _ in range(3)])
        ang = rnd.uniform(0, math.pi)
        # rotation world -> eye, row-major then stored column-major
        c, s = math.cos(ang), math.sin(ang)
        x, y, z = ax
        R = [[c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
             [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
             [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)]]
        n = unit([rnd.gauss(0, 1) for _ in range(3)])
        p = [rnd.uniform(-500, 500), rnd.uniform(-500, 500), -rnd.uniform(1, 4000)]
        d = unit([rnd.gauss(0, 1) for _ in range(3)])
        col = [rnd.uniform(0, 400) for _ in range(3)] + [rnd.choice([0.0, 0.5, 1.0, rnd.random()])]
        sh = rnd.choice([0.0, 0.25, 1.0])
        cases.append((R, n, p, d, col, sh))
    stdin = ""
    for R, n, p, d, col, sh in cases:
        colmaj = [R[row][colm] for colm in range(3) for row in range(3)]
        stdin += "T " + " ".join(repr(v) for v in colmaj + n + p + d + col + [sh]) + "\n"
    rows = build_run(cxx, td, "shader", prog, stdin, "c++").strip().split("\n")
    lit = 0
    for (R, n, p, d, col, sh), line in zip(cases, rows):
        g = list(map(float, line.split()))
        nw = [sum(R[r][k] * n[r] for r in range(3)) for k in range(3)]   # R^T n
        cth = dot(nw, d)
        if cth <= 0:
            want = [0.0, 0.0, 0.0]
        else:
            a = (1 - col[3]) + col[3] * cth
            want = [a * sh * c for c in col[:3]]
            lit += sh > 0
        if any(abs(x - y) > 1e-3 * max(1, abs(y)) for x, y in zip(g[:3], want)):
            errors.append("SunTerm: got %s, want %s (cos %g)" % (g[:3], want, cth))
        if cth > 0:
            if any(abs(x - y) > 1e-3 for x, y in zip(g[6:9], nw)):
                errors.append("SunTerm: SunShadow sees normal %s, want the world normal %s" % (g[6:9], nw))
            if abs(g[9] + p[2]) > 1e-2 or abs(g[3] - (p[0] + 1000)) > 1e-2:
                errors.append("SunTerm: SunShadow sees view depth %g at %s, want %g at "
                              "DlShadowWorldPos(p)" % (g[9], g[3:6], -p[2]))
        if len(errors) > 8:
            break
    if lit < 100:
        errors.append("SunTerm: only %d lit cases; the check has gone blind" % lit)

    # SunShadow: the cascade, the offset, the bias, the taps
    cases = []
    for _ in range(300):
        n = rnd.randint(1, 4)
        sp = sorted(rnd.uniform(50, 8000) for _ in range(4))
        tex = [rnd.uniform(0.5, 30) for _ in range(4)]
        par = [n, rnd.uniform(0, 0.01), rnd.uniform(0, 3)]
        vd = rnd.choice([rnd.uniform(1, 9000), sp[rnd.randint(0, 3)]])
        wp = [rnd.uniform(-1, 1) for _ in range(3)]
        nw = unit([rnd.gauss(0, 1) for _ in range(3)])
        res = rnd.choice([256, 1024, 2048])
        cases.append((wp, nw, vd, sp, tex, par, res))
    stdin = "".join("X " + " ".join(repr(float(v)) for v in wp + nw + [vd] + sp + tex + par) + " %d %d\n" % (res, res)
                    for wp, nw, vd, sp, tex, par, res in cases)
    rows = build_run(cxx, td, "shader", prog, stdin, "c++").strip().split("\n")
    for (wp, nw, vd, sp, tex, par, res), line in zip(cases, rows):
        s, taps, mx, my, layer, ref, spread = list(map(float, line.split()))
        n = int(par[0])
        c = 0
        for k in range(3):
            if k < n - 1 and vd > sp[k]:
                c = k + 1
        q = [w + v * par[2] * tex[c] for w, v in zip(wp, nw)]
        q[2] += 0.01 * (c + 1)
        if int(layer) != c:
            errors.append("SunShadow: view depth %g with splits %s, %d cascades: layer %g, want %d"
                          % (vd, sp, n, layer, c))
        if abs(mx - q[0]) > 1e-5 * max(1.0, abs(q[0])) or abs(my - q[1]) > 1e-5 * max(1.0, abs(q[1])):
            errors.append("SunShadow: looks at (%g, %g), want the point moved %g texels along the normal (%g, %g)"
                          % (mx, my, par[2], q[0], q[1]))
        if abs(ref - (q[2] - par[1])) > 1e-6 * max(1.0, abs(q[2])) + 2e-7:
            errors.append("SunShadow: compares %g, want %g (biased nearer by u_sunparams.y)" % (ref, q[2] - par[1]))
        if int(taps) != 4 or abs(spread - 1.0 / res) > 1e-6 or abs(s - 0.75) > 1e-6:
            errors.append("SunShadow: %d taps spread %g, result %g; want 4 half a texel each way, averaged"
                          % (taps, spread, s))
        if len(errors) > 8:
            break
    if errors:
        raise Fail("shader:\n  " + "\n  ".join(errors[:10]))


# ---------------------------------------------------------------- the pins

def check_pins():
    sh, shh, dl, rt = TEXTS[SH], TEXTS[SHH], TEXTS[DLIGHT], TEXTS[RT]
    errors = []
    draw = c_function(sh, "static void SUN_Draw (void)")
    order = ["R_ClearBufferfv (GL_DEPTH, 0, &zero);", "pass.model[14] = SUN_OPEN / sun_c[c].kz;",
             "R_SetDepthFunc (GL_ALWAYS);", "R_DrawElements (GL_TRIANGLES, sun_nskyverts, GL_UNSIGNED_INT, NULL);",
             "R_SetDepthFunc (GL_LESS);",
             "runs = SUN_BuildRuns (sun_c[c].key[0], sun_c[c].key[1], sun_c[c].key[2]);",
             "R_MultiDrawElements (GL_TRIANGLES, sun_counts, GL_UNSIGNED_INT, sun_offsets, runs);"]
    pos = [draw.find(x) for x in order]
    if -1 in pos or pos != sorted(pos):
        errors.append("SUN_Draw: clear dark, open the sky at SUN_OPEN over everything, then keep the nearest "
                      "caster: %s" % [o for o, p in zip(order, pos) if p < 0])
    if "float\t\tzero = 0.0f;" not in draw:
        errors.append("SUN_Draw: a cascade starts dark (depth 0): a column no sky face opens is rock")
    if not re.search(r"for \(i = 0; i < 3; i\+\+\)\s*pass\.model\[i \* 4 \+ 2\] = 0\.0f;", draw):
        errors.append("SUN_Draw: the sky's depth row must be zeroed, so it lands at SUN_OPEN whatever its height")
    sky = c_function(sh, "static void SUN_BuildSky (const qmodel_t *m)")
    if "(s->flags & SURF_DRAWSKY) && s->numedges >= 3" not in sky:
        errors.append("SUN_BuildSky must take the world's sky faces")
    # GL takes the 1.0 sentinel; -gpu takes no depth upload and binds 0, so
    # its own 2D-array shadow placeholder fills the slot (gpu_unrouted 0).
    if not re.search(r"R_BindTextureTarget \(SUNSHADOW_TMU, GL_TEXTURE_2D_ARRAY,\s*"
                     r"sun_on \? sun_tex : SH_GPU \(\) \? 0 : SUN_NoneTexture \(\)\);", sh):
        errors.append("R_Shadow_Draw must bind the cascades, or the none texture (GL) / 0 (-gpu), every frame (#526)")
    prep = c_function(sh, "void R_Shadow_Prepare (void)")
    if not re.search(r"if \(!sh_failed && R_LightCluster_Available \(\) && world_vao && cl\.worldmodel &&\s*"
                     r"SH_BuildPrograms \(\) && SH_EnsureSurfaces \(\)\)\s*SUN_Prepare \(\);\s*else\s*sun_on = false;",
                     prep):
        errors.append("R_Shadow_Prepare must prepare the sun whatever r_dlight_occlusion says")
    if prep.find("memset (&sh_block, 0, sizeof(sh_block));") < 0 or \
            prep.find("memset (&sh_block, 0, sizeof(sh_block));") > prep.find("SUN_Prepare ();"):
        errors.append("R_Shadow_Prepare must clear the block (u_sundir.w) before SUN_Prepare fills it")
    sp = c_function(sh, "static void SUN_Prepare (void)")
    for p in ("if (n <= 0 || !R_RTLights_Sun (tosun, color, &as))", "sh_block.sundir[3] = 1.0f;",
              "sh_block.suncolor[3] = as;", "sh_block.sunparams[0] = (float)n;",
              "memcpy (sh_block.sunvp[c], tex, sizeof(tex));", "sh_block.sunsplit[c] = split;",
              "sh_block.suntexel[c] = texel;", "memcmp (sc->key, key, sizeof(key)) || memcmp (sc->L, L, sizeof(L))",
              "if (n > SUN_MAX_CASCADES)\n\t\tn = SUN_MAX_CASCADES;"):
        if p not in sp:
            errors.append("SUN_Prepare: missing `%s`" % p.replace("\n", "\\n").replace("\t", " "))
    i_sun = dl.find("if (!folded && u_sundir.w > 0.0) {\n        rtsum = SunTerm(p, N);")
    i_loop = dl.find("for (int w = 0; w < 4; w++) {", dl.find("vec3 ClusteredDlightMat("))
    if i_sun < 0 or i_loop < 0 or i_sun > i_loop:
        errors.append("ClusteredDlight must seed the static sum with the sun, before the lights, under r_rtworld")
    if "#define SUNSHADOW_TMU\t\t19" not in shh or "#define SUN_MAX_CASCADES\t4" not in shh:
        errors.append("gl_shadow.h: SUNSHADOW_TMU 19 and SUN_MAX_CASCADES 4")
    for name, val in (("r_rtsun_cascades", "4"), ("r_rtsun_resolution", "1024"), ("r_rtsun_distance", "0")):
        if not re.search(r'cvar_t\t%s = \{"%s", "%s", CVAR_ARCHIVE\};' % (name, name, val), sh):
            errors.append("%s must default to %s, archived" % (name, val))
        if "Cvar_RegisterVariable (&%s);" % name not in sh:
            errors.append("%s must be registered" % name)
    if 'cvar_t\tr_rtsun = {"r_rtsun", "", CVAR_NONE};' not in rt or "Cvar_RegisterVariable (&r_rtsun);" not in rt:
        errors.append("r_rtsun must be an unarchived override, empty by default, registered")
    if "python3 tools/test_rtsun.py" not in TEXTS[EXT]:
        errors.append("extended.yml must run tools/test_rtsun.py")
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    (SH, "basis: handedness flipped", "\tv[0] = u[1] * L[2] - u[2] * L[1];\n\tv[1] = u[2] * L[0] - u[0] * L[2];\n"
     "\tv[2] = u[0] * L[1] - u[1] * L[0];", "\tv[0] = L[1] * u[2] - L[2] * u[1];\n\tv[1] = L[2] * u[0] - L[0] * u[2];\n"
     "\tv[2] = L[0] * u[1] - L[1] * u[0];"),
    (SH, "basis: no fallback axis straight down", "if (fabsf (L[2]) > 0.99f)", "if (fabsf (L[2]) > 1.5f)"),
    (SH, "cascade: reach ignores the view's width", "r = ceilf (f * sqrtf (1.0f + tx * tx + ty * ty) / 16.0f) * 16.0f;",
     "r = ceilf (f / 16.0f) * 16.0f;"),
    (SH, "cascade: no margin", "R = r * 1.25f;", "R = r;"),
    (SH, "cascade: no snap", "cu = floorf ((eye[0] * u[0] + eye[1] * u[1] + eye[2] * u[2]) / step + 0.5f) * step;",
     "cu = eye[0] * u[0] + eye[1] * u[1] + eye[2] * u[2];"),
    (SH, "cascade: snap off the texel grid", "step = texel * floorf (R / 8.0f / texel);", "step = R / 7.0f;"),
    (SH, "cascade: snap every texel", "step = texel * floorf (R / 8.0f / texel);", "step = texel;"),
    (SH, "cascade: depth range short", "z = SUN_Z0 + (dmax - dmin) + 16.0f;", "z = SUN_Z0 + (dmax - dmin) * 0.5f;"),
    (SH, "cascade: receiver depth off the pass's", "tex[14] = (SUN_Z0 - dmin) * *kz;", "tex[14] = (SUN_Z0 - dmax) * *kz;"),
    (SH, "cascade: pass depth unshifted", "model[14] = SUN_Z0 - dmin;", "model[14] = SUN_Z0;"),
    (SH, "cascade: t uses u", "tex[i * 4 + 1] = v[i] / (2.0f * R);", "tex[i * 4 + 1] = u[i] / (2.0f * R);"),
    (SH, "cascade: no squeeze undo", "vp[0] = 1.0f / (SUN_SQUEEZE * R);", "vp[0] = 1.0f / R;"),
    (SH, "cascade: texel of the half-width", "texel = 2.0f * R / (float)res;", "texel = R / (float)res;"),
    (SH, "split: pure log", "#define SUN_LAMBDA\t0.9f", "#define SUN_LAMBDA\t1.5f"),
    (SH, "split: off by one", "float\tt = (float)(i + 1) / (float)n;", "float\tt = (float)i / (float)n;"),
    (SH, "runs: no cull", "if (o[1] < cu - R || o[0] > cu + R || o[3] < cv - R || o[2] > cv + R)",
     "if (0)"),
    (SH, "runs: v ignored", "if (o[1] < cu - R || o[0] > cu + R || o[3] < cv - R || o[2] > cv + R)",
     "if (o[1] < cu - R || o[0] > cu + R)"),
    (SH, "runs: no merge", "s = &sun_model->surfaces[sun_list[i]];\n\t\tif (len && s->vbo_firstindex == first + len)",
     "s = &sun_model->surfaces[sun_list[i]];\n\t\tif (0)"),
    (SH, "runs: last run dropped", "\tif (len)\n\t{\n\t\tsun_counts[n] = len;\n\t\tsun_offsets[n++] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));\n\t}\n\treturn n;",
     "\treturn n;"),
    (SH, "draw: cleared lit", "float\t\tzero = 0.0f;", "float\t\tzero = 1.0f;"),
    (SH, "draw: no sky", "R_DrawElements (GL_TRIANGLES, sun_nskyverts, GL_UNSIGNED_INT, NULL);", "(void)0;"),
    (SH, "draw: sky depth-tested", "\t\t\tR_SetDepthFunc (GL_ALWAYS);\n", ""),
    (SH, "draw: sky at its height", "\t\t\tfor (i = 0; i < 3; i++)\n\t\t\t\tpass.model[i * 4 + 2] = 0.0f;\n", ""),
    (SH, "frame: none texture missing", "sun_on ? sun_tex : SH_GPU () ? 0 : SUN_NoneTexture ()", "sun_tex"),
    (SH, "frame: -gpu given the GL sentinel", "sun_on ? sun_tex : SH_GPU () ? 0 : SUN_NoneTexture ()",
     "sun_on ? sun_tex : SUN_NoneTexture ()"),
    (SH, "frame: sun needs occlusion 2", "\tif (!sh_failed && R_LightCluster_Available () && world_vao && cl.worldmodel &&\n\t    SH_BuildPrograms () && SH_EnsureSurfaces ())\n\t\tSUN_Prepare ();",
     "\tif (r_dlight_occlusion.integer >= 2 && !sh_failed && R_LightCluster_Available () && world_vao && cl.worldmodel &&\n\t    SH_BuildPrograms () && SH_EnsureSurfaces ())\n\t\tSUN_Prepare ();"),
    (SH, "prepare: cache ignores the direction", "memcmp (sc->key, key, sizeof(key)) || memcmp (sc->L, L, sizeof(L))",
     "memcmp (sc->key, key, sizeof(key))"),
    (SH, "prepare: no cascade cap", "if (n > SUN_MAX_CASCADES)\n\t\tn = SUN_MAX_CASCADES;", "if (0)\n\t\tn = SUN_MAX_CASCADES;"),
    (SH, "default cascades", '"r_rtsun_cascades", "4"', '"r_rtsun_cascades", "0"'),
    (RT, "sun: on without r_rtworld", "\tif (!R_RTLights_Shading ())\n\t\treturn 0;\n\tif (r_rtsun.string[0])",
     "\tif (r_rtsun.string[0])"),
    (RT, "sun: no lightstyle", "s = light * RTL_RANGESCALE * (float)d_lightstylevalue[0] * (1.0f / 256.0f);",
     "s = light * RTL_RANGESCALE;"),
    (RT, "sun: no rangescale", "s = light * RTL_RANGESCALE * (float)d_lightstylevalue[0] * (1.0f / 256.0f);",
     "s = light * (float)d_lightstylevalue[0] * (1.0f / 256.0f);"),
    (RT, "sun: toward the travel direction", "tosun[i] = -dir[i];", "tosun[i] = dir[i];"),
    (RT, "sun: map flag ignored", "if (!(rtl_world.flags & RTW_SUN))\n\t\t\treturn 0;", "if (0)\n\t\t\treturn 0;"),
    (RT, "sun: dark sun on", "if (light <= 0.0f)\n\t\treturn 0;", "if (light < 0.0f)\n\t\treturn 0;"),
    (RT, "sun: 0-255 colour unscaled", "\t\telse if (c[0] > 1.0f || c[1] > 1.0f || c[2] > 1.0f)\n\t\t\tfor (i = 0; i < 3; i++)\n\t\t\t\tc[i] /= 255.0f;\n", ""),
    (RT, "sun: pitch sign", "dir[2] = sinf (m[1]);", "dir[2] = -sinf (m[1]);"),
    (DLIGHT, "shader: back faces lit", "if (c <= 0.0) return vec3(0.0);", ""),
    (DLIGHT, "shader: no anglescale", "float a = (1.0 - u_suncolor.w) + u_suncolor.w * c;", "float a = c;"),
    (DLIGHT, "shader: eye-space normal", "highp vec3 nw = transpose(mat3(u_lightview)) * N;", "highp vec3 nw = N;"),
    (DLIGHT, "shader: unshadowed", "return a * SunShadow(DlShadowWorldPos(p), nw, -p.z) * u_suncolor.rgb;",
     "return a * u_suncolor.rgb;"),
    (DLIGHT, "shader: cascade off by one", "if (k < n - 1 && vd > u_sunsplit[k]) c = k + 1;",
     "if (k < n && vd > u_sunsplit[k]) c = k + 1;"),
    (DLIGHT, "shader: no normal offset", "highp vec3 q = (u_sunvp[c] * vec4(wp + nw * (u_sunparams.z * u_suntexel[c]), 1.0)).xyz;",
     "highp vec3 q = (u_sunvp[c] * vec4(wp, 1.0)).xyz;"),
    (DLIGHT, "shader: bias away", "highp float ref = q.z - u_sunparams.y;", "highp float ref = q.z + u_sunparams.y;"),
    (DLIGHT, "shader: one tap", "    return 0.25 * sum;", "    return texture(u_sunshadowmap, vec4(q.x, q.y, float(c), ref));"),
    (DLIGHT, "shader: sun outside r_rtworld", "if (!folded && u_sundir.w > 0.0) {",
     "if (u_sundir.w > 0.0) {"),
]


def run_all(cc, cxx, td):
    check_geometry(cc, td)
    check_sun(cc, td)
    check_shader(cxx, td)
    check_pins()


TEXTS = {}


def main():
    global TEXTS
    cc = shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    cxx = shutil.which("g++") or shutil.which("c++") or shutil.which("clang++")
    if not cc or not cxx:
        sys.exit("FAIL: needs a C and a C++ compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        TEXTS = dict(base)
        try:
            run_all(cc, cxx, td)
        except Fail as f:
            sys.exit("FAIL: the sun's cascades (#158 slice 4):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            TEXTS = dict(base)
            TEXTS[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, cxx, td)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS the sun's cascades (#158 slice 4, #198): basis, cascades, splits, caster runs, the sun term "
          "and the shader's lookup run as built; the pins hold; %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
