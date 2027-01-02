#!/usr/bin/env python3
"""Auto exposure, r_hdr_irisadaptation (#1304 P1).

The eye's arithmetic runs on the GPU (engine/shaders/exposure.inc, read by
sexposure_frag.glsl); gl_exposure_math.h is the C that feeds it.  This
compiles both, and the shader's main() itself, and runs them:

  luma      AE_LogLuma is log2 of Rec. 709 luma, white is 0, black is the
            floor's finite log, never -inf
  target    AE_Target against FTEQW's R_UpdateHDR (engine/gl/gl_rlight.c)
            written out independently: bound (min, multiplier / lev, max),
            lev the frame's light over AE_KEY; multiplier 2 keeps a frame of
            geometric mean 0.08 (a lit Hexen II room) at exactly 1
  step      AE_Step against FTEQW's if / else-if rate limit and second
            bound, on seeded cases with prev inside and outside [lo, hi]:
            never more than fade_up * dt brighter or fade_down * dt darker,
            never past the target, and N frames of dt land where one frame
            of N * dt does (frame-rate independent)
  sanitize  AE_Bounds, AE_NonNegative and AE_Reset on NaN, infinities,
            negatives, min > max, the first frame, a map change, a gap and
            a clock that ran backwards
  passes    sexposure_frag.glsl's main(), compiled as C++ against a GLSL
            shim and run pass by pass as PP_AutoExposure runs it (the
            64x64 luminance target, the 2x2 reductions down to one texel,
            the adapt pass, the apply pass that is End3D's copy of the
            scene): a 256x256 scene comes out at exactly its geometric
            mean, a status bar outside the 3D view does not move it, a walk
            from a dark corridor into a bright yard follows FTEQW's trace
            frame by frame, and the apply pass copies every pixel as a
            GL_NEAREST blit would, upscaled, times the exposure, alpha kept
  pins      the cvars at FTEQW's names and defaults, registered; the
            program row on every tier; ExposureParams against ae_params_t;
            End3D measuring only under PP_AutoExposureOn, which needs r_hdr,
            and applying it in the copy of the scene to the composite (its
            own pass in place of the blit, or spp_frag's multiply in
            PP_BlitWith3DEffects, cleared for EndFrame's pass) before the 2D and
            the diamond bloom; the menu row and USAGE

Then every mutant in MUTANTS must fail one of them.  Needs cc and c++.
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
INC = "engine/shaders/exposure.inc"
FRAG = "engine/shaders/sexposure_frag.glsl"
MATH = "engine/h2shared/gl_exposure_math.h"
PP = "engine/h2shared/gl_postprocess.c"
PPH = "engine/h2shared/gl_postprocess.h"
TABLE = "engine/h2shared/gl_shader.c"
PROGID = "engine/h2shared/gl_progid.h"
MENU = "engine/hexen2/menu.c"
USAGE = "USAGE.md"
SPP = "engine/shaders/spp_frag.glsl"
FILES = (INC, FRAG, MATH, PP, PPH, TABLE, PROGID, MENU, USAGE, SPP)

# FTEQW's renderer.c, origin/master f09ac7cc.
FTEQW_DEFAULTS = {
    "r_hdr_irisadaptation": "0",
    "r_hdr_irisadaptation_multiplier": "2",
    "r_hdr_irisadaptation_minvalue": "0.5",
    "r_hdr_irisadaptation_maxvalue": "4",
    "r_hdr_irisadaptation_fade_down": "0.5",
    "r_hdr_irisadaptation_fade_up": "0.1",
}
KEY = 0.04


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text()


def strip_comments(t):
    t = re.sub(r"/\*.*?\*/", " ", t, flags=re.S)
    return re.sub(r"//[^\n]*", " ", t)


def squash(t):
    return re.sub(r"\s+", "", strip_comments(t))


def function(text, sig, where):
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
    raise Fail("%s: unbalanced %s" % (where, sig))


# ---------------------------------------------------------------- C half

MATH_DRIVER = r"""
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
/* GLSL builtins the shared subset uses, as GLSL defines them. */
static float clamp (float x, float lo, float hi) { return fminf (fmaxf (x, lo), hi); }
#define max(a, b) fmaxf ((a), (b))
#include "exposure.inc"
#include "gl_exposure_math.h"

int main (void)
{
	char op[32];
	double a[8];
	while (scanf ("%31s", op) == 1)
	{
		if (!strcmp (op, "luma"))
		{
			scanf ("%lf %lf %lf", &a[0], &a[1], &a[2]);
			printf ("%.9g\n", (double)AE_LogLuma ((float)a[0], (float)a[1], (float)a[2]));
		}
		else if (!strcmp (op, "target"))
		{
			scanf ("%lf %lf %lf %lf", &a[0], &a[1], &a[2], &a[3]);
			printf ("%.9g\n", (double)AE_Target ((float)a[0], (float)a[1], (float)a[2], (float)a[3]));
		}
		else if (!strcmp (op, "step"))
		{
			scanf ("%lf %lf %lf %lf %lf %lf %lf", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6]);
			printf ("%.9g\n", (double)AE_Step ((float)a[0], (float)a[1], (float)a[2], (float)a[3],
							   (float)a[4], (float)a[5], (float)a[6]));
		}
		else if (!strcmp (op, "bounds"))
		{
			float lo, hi;
			scanf ("%lf %lf", &a[0], &a[1]);
			AE_Bounds ((float)a[0], (float)a[1], &lo, &hi);
			printf ("%.9g %.9g\n", (double)lo, (double)hi);
		}
		else if (!strcmp (op, "nonneg"))
		{
			scanf ("%lf", &a[0]);
			printf ("%.9g\n", (double)AE_NonNegative ((float)a[0]));
		}
		else if (!strcmp (op, "reset"))
		{
			float dt = -1.0f;
			int r;
			scanf ("%lf %lf %lf %lf", &a[0], &a[1], &a[2], &a[3]);
			r = AE_Reset (a[0], a[1], (const void *)(size_t)a[2], (const void *)(size_t)a[3], &dt);
			printf ("%d %.9g\n", r, (double)dt);
		}
		else if (!strcmp (op, "consts"))
			printf ("%.9g %.9g %.9g %.9g %.9g\n", (double)AE_KEY, (double)AE_FLOOR,
				(double)AE_EXPOSURE_FLOOR, (double)AE_EXPOSURE_CEIL, (double)AE_RESET);
		fflush (stdout);
	}
	return 0;
}
"""


def build(compiler, td, name, files, source, lang_flags):
    d = Path(td) / name
    d.mkdir(exist_ok=True)
    for fn, text in files.items():
        (d / fn).write_text(text)
    (d / "main.src").write_text(source)
    exe = d / "run"
    r = subprocess.run([compiler] + lang_flags + ["-O1", "-I", str(d), "-o", str(exe), str(d / "main.src"), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build (%s):\n%s" % (name, r.stderr[-3000:]))
    return exe


class Proc:
    def __init__(self, exe):
        self.exe = exe

    def run(self, lines):
        r = subprocess.run([str(self.exe)], input="\n".join(lines) + "\n", capture_output=True, text=True,
                           timeout=60)
        if r.returncode:
            raise Fail("%s exited %d: %s" % (self.exe, r.returncode, r.stderr[-500:]))
        return r.stdout.split("\n")[:len(lines)]


def f32(x):
    """Round to the nearest float32, as the C does."""
    import struct
    return struct.unpack("f", struct.pack("f", x))[0]


def close(a, b, rel=2e-6, absol=1e-6):
    if math.isinf(a) or math.isinf(b) or math.isnan(a) or math.isnan(b):
        return a == b or (math.isnan(a) and math.isnan(b))
    return abs(a - b) <= absol + rel * max(abs(a), abs(b))


def fteqw_target(logavg, multiplier, lo, hi):
    """R_UpdateHDR's first half: lev = multiplier / lev; lev = bound (min, lev, max).
    Its lev is the light at the player's feet; ours is the frame's geometric
    mean over AE_KEY, the light that keeps multiplier 1 at exposure 1."""
    lev = 2.0 ** logavg / KEY
    lev = multiplier / lev
    return min(max(lev, lo), hi)


def fteqw_step(last, lev, dt, up, down, lo, hi):
    """R_UpdateHDR's second half, as written there."""
    if lev > last + up * dt:
        lev = last + up * dt
    elif lev < last - down * dt:
        lev = last - down * dt
    return min(max(lev, lo), hi)


def check_math(p):
    errs = []
    consts = [float(x) for x in p.run(["consts"])[0].split()]
    if not close(consts[0], KEY):
        errs.append("AE_KEY is %g, want %g (multiplier 2 must keep a 0.08 frame at exposure 1)" % (consts[0], KEY))

    # luma
    rnd = random.Random(1304)
    cases = [(1, 1, 1), (0, 0, 0), (-1, -2, -3), (0.5, 0.25, 0.125), (4, 0, 0), (0, 0, 2), (1e-9, 0, 0)]
    cases += [(rnd.uniform(0, 4), rnd.uniform(0, 4), rnd.uniform(0, 4)) for _ in range(40)]
    out = p.run(["luma %r %r %r" % c for c in cases])
    for (r, g, b), o in zip(cases, out):
        want = math.log2(max(0.2126 * r + 0.7152 * g + 0.0722 * b, 1e-4))
        got = float(o)
        if not math.isfinite(got) or not close(got, want, 1e-5, 1e-5):
            errs.append("AE_LogLuma(%g, %g, %g) = %s, want %.6g" % (r, g, b, o, want))
            break

    # target, against FTEQW's bound
    tc = [(math.log2(0.08), 2, 0.5, 4), (math.log2(0.04), 1, 0.5, 4), (math.log2(1e-4), 2, 0.5, 4),
          (math.log2(4.0), 2, 0.5, 4), (0.0, 0, 0.5, 4)]
    tc += [(rnd.uniform(-13.3, 3), rnd.uniform(0, 8), lo, lo + rnd.uniform(0, 10))
           for lo in (rnd.uniform(1 / 64, 4) for _ in range(60))]
    out = p.run(["target %r %r %r %r" % c for c in tc])
    for c, o in zip(tc, out):
        want = fteqw_target(*c)
        if not close(float(o), want, 1e-5, 1e-6):
            errs.append("AE_Target(%r) = %s, FTEQW's bound gives %.7g" % (c, o, want))
            break
    if not close(float(out[0]), 1.0, 1e-5):
        errs.append("multiplier 2 at a frame of geometric mean 0.08 gives exposure %s, want 1" % out[0])

    # step, against FTEQW's rate limit
    sc = []
    for _ in range(300):
        lo = rnd.uniform(1 / 64, 2)
        hi = lo + rnd.uniform(0, 6)
        prev = rnd.uniform(lo - 1, hi + 1) if rnd.random() < 0.2 else rnd.uniform(lo, hi)
        sc.append((prev, rnd.uniform(lo, hi), rnd.choice([0.0, 1 / 250, 1 / 72, 1 / 30, 0.1, 0.49]),
                   rnd.choice([0.0, 0.1, 0.5, 2.0]), rnd.choice([0.0, 0.1, 0.5, 2.0]), lo, hi))
    out = p.run(["step %r %r %r %r %r %r %r" % c for c in sc])
    for c, o in zip(sc, out):
        prev, target, dt, up, down, lo, hi = c
        got = float(o)
        want = fteqw_step(*c)
        if not close(got, want, 1e-5, 1e-6):
            errs.append("AE_Step(prev %g, target %g, dt %g, up %g, down %g, [%g, %g]) = %s, FTEQW gives %.7g"
                        % (prev, target, dt, up, down, lo, hi, o, want))
            break
        if lo <= prev <= hi:
            if got > prev + up * dt + 1e-5 or got < prev - down * dt - 1e-5:
                errs.append("AE_Step moved %g -> %g, faster than up %g / down %g over %g s" % (prev, got, up, down, dt))
                break
            if (got - target) * (prev - target) < -1e-6 * max(1.0, abs(prev - target)):
                errs.append("AE_Step overshot: %g -> %g past target %g" % (prev, got, target))
                break

    # frame-rate independence: 72 frames of 1/72 s land where one of 1 s does
    for prev, target, up, down in ((4.0, 1.0, 0.1, 0.5), (0.5, 4.0, 0.1, 0.5), (2.0, 2.7, 0.3, 0.3)):
        e = prev
        lines = []
        for _ in range(72):
            e = float(p.run(["step %r %r %r %r %r 0.5 4" % (e, target, 1 / 72, up, down)])[0])
        one = float(p.run(["step %r %r 1 %r %r 0.5 4" % (prev, target, up, down)])[0])
        if not close(e, one, 1e-4, 1e-4):
            errs.append("72 frames of 1/72 s reach %g, one frame of 1 s reaches %g: the fade depends on the frame rate"
                        % (e, one))

    # bounds
    nan, inf = float("nan"), float("inf")
    for mn, mx, lo, hi in ((0.5, 4, 0.5, 4), (4, 0.5, 4, 4), (nan, 4, 1 / 64, 4), (0.5, nan, 0.5, 0.5),
                           (-3, -1, 1 / 64, 1 / 64), (0, 0, 1 / 64, 1 / 64), (100, 200, 64, 64),
                           (1, inf, 1, 64), (-inf, inf, 1 / 64, 64)):
        got = [float(x) for x in p.run(["bounds %r %r" % (mn, mx)])[0].split()]
        if not (close(got[0], lo) and close(got[1], hi)):
            errs.append("AE_Bounds(%g, %g) = [%g, %g], want [%g, %g]" % (mn, mx, got[0], got[1], lo, hi))
    for v, want in ((nan, 0), (-1, 0), (0, 0), (0.1, f32(0.1)), (inf, 1e6), (3e9, 1e6)):
        got = float(p.run(["nonneg %r" % v])[0])
        if not close(got, want):
            errs.append("AE_NonNegative(%g) = %g, want %g" % (v, got, want))

    # reset: (now, last, world, last world) -> snap, dt
    for now, last, w, lw, snap, dt in ((10.0, 0.0, 1, 1, 1, 0), (0.2, 0.0, 1, 1, 1, 0), (10.0, 9.99, 1, 1, 0, 0.01), (10.0, 9.99, 2, 1, 1, 0),
                                       (10.0, 9.5, 1, 1, 1, 0), (10.0, 9.51, 1, 1, 0, 0.49), (10.0, 10.5, 1, 1, 1, 0),
                                       (10.0, 10.0, 1, 1, 0, 0)):
        got = p.run(["reset %r %r %r %r" % (now, last, w, lw)])[0].split()
        if int(got[0]) != snap or not close(float(got[1]), dt, 1e-5, 1e-6):
            errs.append("AE_Reset(now %g, last %g, world %d vs %d) = snap %s dt %s, want snap %d dt %g"
                        % (now, last, w, lw, got[0], got[1], snap, dt))
    return errs


# ------------------------------------------------------- the shader's main()

SHIM = r"""
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <vector>
#define highp
struct ivec2 { int x, y; ivec2 () : x(0), y(0) {} explicit ivec2 (int a) : x(a), y(a) {}
               ivec2 (int a, int b) : x(a), y(b) {} };
struct vec2 { float x, y; vec2 () : x(0), y(0) {} vec2 (float a, float b) : x(a), y(b) {}
              explicit vec2 (ivec2 v) : x((float)v.x), y((float)v.y) {} };
struct vec3 { float r, g, b; };
static inline vec3 operator* (vec3 v, float s) { vec3 o = { v.r * s, v.g * s, v.b * s }; return o; }
struct vec4 {
	union { struct { float x, y, z, w; }; struct { float r, g, b, a; }; };
	vec4 () : x(0), y(0), z(0), w(0) {}
	vec4 (double a_, double b_, double c_, double d_) : x((float)a_), y((float)b_), z((float)c_), w((float)d_) {}
	vec4 (vec3 v, double d_) : x(v.r), y(v.g), z(v.b), w((float)d_) {}
	vec2 xy_ () const { return vec2 (x, y); }
	vec2 zw_ () const { return vec2 (z, w); }
	vec3 rgb_ () const { vec3 v = { x, y, z }; return v; }
};
static inline ivec2 to_ivec2 (vec2 v) { return ivec2 ((int)v.x, (int)v.y); }
static inline ivec2 operator* (ivec2 a, int s) { return ivec2 (a.x * s, a.y * s); }
static inline ivec2 operator+ (ivec2 a, ivec2 b) { return ivec2 (a.x + b.x, a.y + b.y); }
static inline ivec2 operator- (ivec2 a, int s) { return ivec2 (a.x - s, a.y - s); }
static inline vec2 operator+ (vec2 a, vec2 b) { return vec2 (a.x + b.x, a.y + b.y); }
static inline vec2 operator- (vec2 a, vec2 b) { return vec2 (a.x - b.x, a.y - b.y); }
static inline vec2 operator* (vec2 a, vec2 b) { return vec2 (a.x * b.x, a.y * b.y); }
static inline vec2 operator* (vec2 a, double s) { return vec2 ((float)(a.x * s), (float)(a.y * s)); }
static inline vec2 operator+ (vec2 a, double s) { return vec2 ((float)(a.x + s), (float)(a.y + s)); }
static inline vec2 operator/ (vec2 a, double s) { return vec2 ((float)(a.x / s), (float)(a.y / s)); }
static inline float clamp (float x, float lo, float hi) { return fminf (fmaxf (x, lo), hi); }
static inline int clampi (int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline ivec2 clamp (ivec2 v, ivec2 lo, ivec2 hi) { return ivec2 (clampi (v.x, lo.x, hi.x), clampi (v.y, lo.y, hi.y)); }
static inline float max (float a, float b) { return fmaxf (a, b); }
struct sampler2D { int w, h; std::vector<vec4> *px; };
static inline ivec2 textureSize (sampler2D s, int) { return ivec2 (s.w, s.h); }
static vec4 texelFetch (sampler2D s, ivec2 p, int)
{
	if (p.x < 0 || p.y < 0 || p.x >= s.w || p.y >= s.h)
	{
		fprintf (stderr, "texelFetch out of bounds: (%d, %d) in %dx%d\n", p.x, p.y, s.w, s.h);
		exit (3);
	}
	return (*s.px)[p.y * s.w + p.x];
}
static vec4 gl_FragCoord;
"""

HARNESS = r"""
struct tex { int w, h; std::vector<vec4> px; tex (int a, int b) : w(a), h(b), px(a * b) {} };
static sampler2D bind (tex &t) { sampler2D s = { t.w, t.h, &t.px }; return s; }
static void draw (float mode, tex &dst)
{
	u_ae0.x = mode;
	for (int y = 0; y < dst.h; y++)
		for (int x = 0; x < dst.w; x++)
		{
			gl_FragCoord = vec4 (x + 0.5, y + 0.5, 0.5, 1.0);
			v_uv = vec2 ((float)((x + 0.5) / dst.w), (float)((y + 0.5) / dst.h));
			main_ ();
			dst.px[y * dst.w + x] = fragColor;
		}
}

int main (void)
{
	int sw, sh, frames;
	double mult, lo, hi, up, down;
	std::vector<tex> lv;
	tex exp_[2] = { tex (1, 1), tex (1, 1) };
	int cur = 0;
	for (int i = 0; i < AE_LEVELS; i++)
		lv.push_back (tex (AE_LUM_SIZE >> i, AE_LUM_SIZE >> i));
	if (scanf ("%lf %lf %lf %lf %lf", &mult, &lo, &hi, &up, &down) != 5)
		return 2;
	u_ae0 = vec4 (0, mult, lo, hi);
	while (scanf ("%d %d %d", &sw, &sh, &frames) == 3)
	{
		double v0, v1, v2, v3, dt, reset;
		tex scene (sw, sh);
		scanf ("%lf %lf %lf %lf %lf %lf", &v0, &v1, &v2, &v3, &dt, &reset);
		for (int i = 0; i < sw * sh; i++)
		{
			double r, g, b;
			scanf ("%lf %lf %lf", &r, &g, &b);
			scene.px[i] = vec4 (r, g, b, 0.25 + 0.5 * (i % 2));
		}
		u_ae2 = vec4 (v0, v1, v2, v3);
		for (int f = 0; f < frames; f++)
		{
			int next = cur ^ 1;
			u_ae1 = vec4 (f || !reset ? dt : 0.0, up, down, (f == 0 && reset) ? 1.0 : 0.0);
			u_src = bind (scene);
			draw (0, lv[0]);
			for (int i = 1; i < AE_LEVELS; i++)
			{
				u_src = bind (lv[i - 1]);
				draw (1, lv[i]);
			}
			u_src = bind (lv[AE_LEVELS - 1]);
			u_prev = bind (exp_[cur]);
			draw (2, exp_[next]);
			cur = next;
			/* the apply pass: End3D's copy of the scene to a composite
			 * half as large again (r_scale 2/3), times the exposure.
			 * Count the pixels that are not the GL_NEAREST blit's texel
			 * times e, alpha unscaled. */
			int bad = 0;
			if (f == frames - 1)
			{
				int ow = sw + sw / 2, oh = sh + sh / 2;
				float e = exp_[cur].px[0].x;
				tex out (ow, oh);
				u_src = bind (scene);
				u_prev = bind (exp_[cur]);
				draw (3, out);
				for (int y = 0; y < oh; y++)
					for (int x = 0; x < ow; x++)
					{
						vec4 c = scene.px[(int)((y + 0.5) * sh / oh) * sw + (int)((x + 0.5) * sw / ow)];
						vec4 o = out.px[y * ow + x];
						if (o.r != c.r * e || o.g != c.g * e || o.b != c.b * e || o.a != c.a)
							bad++;
					}
			}
			printf ("%.9g %.9g %.9g %d\n", (double)exp_[cur].px[0].x, (double)exp_[cur].px[0].y,
				(double)exp_[cur].px[0].z, bad);
		}
		fflush (stdout);
	}
	return 0;
}
"""


def shader_source(frag, inc, pp):
    m = re.search(r"#define\s+AE_LUM_SIZE\s+(\d+)", pp)
    n = re.search(r"#define\s+AE_LEVELS\s+(\d+)", pp)
    if not m or not n:
        raise Fail("%s: no AE_LUM_SIZE / AE_LEVELS" % PP)
    s = frag.replace('#include "layout.inc"', "").replace('#include "exposure.inc"', inc)
    s = re.sub(r"FRAG_UBO\(0\)\s*uniform\s+ExposureParams\s*\{(.*?)\};", r"\1", s, flags=re.S)
    if "ExposureParams" in strip_comments(s):
        raise Fail("%s: ExposureParams is not one FRAG_UBO(0) block" % FRAG)
    s = re.sub(r"FRAG_TEX\(\d+\)\s*uniform\s+", "", s)
    s = re.sub(r"FRAG_IN\(\d+\)\s*in\s+", "", s)
    s = re.sub(r"FRAG_OUT\(\d+\)\s*out\s+", "", s)
    s = re.sub(r"\.(rgb|xy|zw)\b", r".\1_ ()", s)
    s = re.sub(r"\bivec2\(([^()]*\([^()]*\)[^()]*|[^()]*\* vec2\([^()]*\))\)", r"to_ivec2(\1)", s)
    s = s.replace("void main()", "static void main_ ()")
    if "static void main_ ()" not in s:
        raise Fail("%s: no `void main()`" % FRAG)
    return ("%s\n#define AE_LUM_SIZE_C %s\n#define AE_LEVELS %s\nstatic const int AE_LUM_SIZE_I = %s;\n%s\n"
            % (SHIM, m.group(1), n.group(1), m.group(1), s)).replace(
        "for (int i = 0; i < AE_LEVELS; i++)", "for (int i = 0; i < AE_LEVELS; i++)") + \
        HARNESS.replace("AE_LUM_SIZE >> i", "(AE_LUM_SIZE_I >> i)")


def scene_text(w, h, view, dt, reset, frames, pixel):
    rows = ["%d %d %d" % (w, h, frames), "%r %r %r %r %r %d" % (view + (dt, reset))]
    rows += ["%r %r %r" % pixel(x, y) for y in range(h) for x in range(w)]
    return "\n".join(rows)


def run_passes(exe, params, scenes):
    text = "%r %r %r %r %r\n" % params + "\n".join(scenes) + "\n"
    r = subprocess.run([str(exe)], input=text, capture_output=True, text=True, timeout=600)
    if r.returncode:
        raise Fail("the shader's passes exited %d: %s" % (r.returncode, r.stderr[-800:]))
    return [[float(v) for v in line.split()] for line in r.stdout.strip().split("\n")]


def apply_errors(out, what):
    if out[3]:
        return ["%s: the apply pass got %d pixels wrong, against a GL_NEAREST blit times exposure %g, "
                "alpha unscaled" % (what, out[3], out[0])]
    return []


def luma(c):
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def check_passes(exe):
    errs = []
    params = (2.0, 0.5, 4.0, 0.1, 0.5)
    full = (0.0, 0.0, 1.0, 1.0)

    # A flat grey of luma L: one texel of exactly log2 L, the exposure it
    # asks for, the scene multiplied by it.
    for L in (0.004, 0.08, 0.5):
        out = run_passes(exe, params, [scene_text(64, 64, full, 0.0, 1, 1, lambda x, y: (L, L, L))])[0]
        want = min(max(2 * KEY / L, 0.5), 4.0)
        if not close(out[1], math.log2(L), 1e-5, 1e-5) or not close(out[0], want, 1e-5):
            errs.append("a flat scene of luma %g measures log2 %g (want %g) and exposure %g (want %g)"
                        % (L, out[1], math.log2(L), out[0], want))
        errs += apply_errors(out, "a flat scene of luma %g" % L)

    # 256x256 random HDR: every scene texel is sampled exactly once, so the
    # result is the whole frame's mean log2 luma.
    rnd = random.Random(14)
    px = [(rnd.uniform(0, 3) ** 2, rnd.uniform(0, 3) ** 2, rnd.uniform(0, 3) ** 2) for _ in range(256 * 256)]
    px[5] = (0.0, 0.0, 0.0)
    want = sum(math.log2(max(luma(c), 1e-4)) for c in px) / len(px)
    out = run_passes(exe, params, [scene_text(256, 256, full, 0.0, 1, 1, lambda x, y: px[y * 256 + x])])[0]
    if not close(out[1], want, 1e-4, 1e-4):
        errs.append("a 256x256 frame measures mean log2 luma %g, its true mean is %g" % (out[1], want))
    errs += apply_errors(out, "a 256x256 frame")

    # The 3D view is the bottom 256 of 320 rows; the 64 above are a bright
    # status bar, which must not count.
    view = (0.0, 0.0, 1.0, 256.0 / 320.0)
    out = run_passes(exe, params, [scene_text(256, 320, view, 0.0, 1, 1,
                                              lambda x, y: px[y * 256 + x] if y < 256 else (50.0, 50.0, 50.0))])[0]
    if not close(out[1], want, 1e-4, 1e-4):
        errs.append("a status bar outside the 3D view moved the measure to %g (the view alone is %g)" % (out[1], want))

    # A walk: dark corridor, then a bright yard, at 72 frames a second.  The
    # first frame snaps; the rest follow FTEQW frame by frame.
    dt = 1.0 / 72
    trace = run_passes(exe, params, [scene_text(64, 64, full, dt, 1, 30, lambda x, y: (0.004, 0.004, 0.004)),
                                     scene_text(64, 64, full, dt, 0, 600, lambda x, y: (0.12, 0.12, 0.12)),
                                     scene_text(64, 64, full, dt, 0, 200, lambda x, y: (0.01, 0.01, 0.01))])
    e = None
    for i, (L, n, snap) in enumerate(((0.004, 30, 1), (0.12, 600, 0), (0.01, 200, 0))):
        for f in range(n):
            target = fteqw_target(math.log2(L), *params[:3])
            e = target if (snap and f == 0) else fteqw_step(e, target, dt, params[3], params[4], params[1], params[2])
            got = trace[sum((30, 600, 200)[:i]) + f][0]
            if not close(got, e, 1e-4, 1e-5):
                errs.append("walk, stage %d frame %d: exposure %g, FTEQW's gives %g" % (i, f, got, e))
                return errs
    errs += apply_errors(trace[-1], "the walk's last frame")
    if not close(trace[29][0], 4.0) or not close(trace[629][0], 2 * KEY / 0.12, 1e-4):
        errs.append("the walk did not end each stage adapted: %g in the dark, %g in the yard"
                    % (trace[29][0], trace[429][0]))
    return errs


# ------------------------------------------------------------------ pins

def check_pins(t):
    errs = []
    pp, pps = t[PP], squash(t[PP])
    for name, default in FTEQW_DEFAULTS.items():
        m = re.search(r'cvar_t\s+%s\s*=\s*\{\s*"%s"\s*,\s*"([^"]*)"\s*,\s*CVAR_ARCHIVE\s*\}' % (name, name), pp)
        if not m or m.group(1) != default:
            errs.append("%s: %s must default to FTEQW's %s" % (PP, name, default))
        if "Cvar_RegisterVariable(&%s);" % name not in pps:
            errs.append("%s: %s is not registered" % (PP, name))
    if 'Cmd_AddCommand("r_hdr_irisadaptation_status",PP_AutoExposureStatus_f);' not in pps:
        errs.append("%s: no r_hdr_irisadaptation_status command" % PP)
    if "externcvar_tr_hdr_irisadaptation;" not in squash(t[PPH]):
        errs.append("%s: r_hdr_irisadaptation is not exported for the menu" % PPH)

    # The program, on every tier.
    table = t[TABLE]
    row = re.search(r'\[RPROG_EXPOSURE\]\s*=\s*\{\s*"exposure",\s*RPROG_LINK_PLAIN,\s*\{\s*'
                    r'\{\s*PP_VERT_HEADER,\s*sbloom_vert,\s*"sbloom\.vert"\s*\},\s*'
                    r'\{\s*PP_FRAG_HEADER,\s*sexposure_frag,\s*"sexposure\.frag"\s*\}', table)
    if not row:
        errs.append("%s: no RPROG_EXPOSURE row of sbloom_vert + sexposure_frag" % TABLE)
    elif "USE_GLES" in " ".join(open_conditionals(table[:row.start()])):
        errs.append("%s: RPROG_EXPOSURE must be built on the ES tier too, not under #ifndef USE_GLES" % TABLE)
    if "RPROG_EXPOSURE," not in squash(t[PROGID]):
        errs.append("%s: no RPROG_EXPOSURE" % PROGID)

    # ExposureParams against ae_params_t: three vec4, in this order.
    block = re.search(r"uniform\s+ExposureParams\s*\{(.*?)\}", strip_comments(t[FRAG]), re.S)
    members = re.findall(r"vec4\s+(\w+)\s*;", block.group(1)) if block else []
    if members != ["u_ae0", "u_ae1", "u_ae2"]:
        errs.append("%s: ExposureParams must be vec4 u_ae0, u_ae1, u_ae2, got %s" % (FRAG, members))
    st = re.search(r"typedef struct \{([^{}]*)\} ae_params_t;", pp)
    if not st or re.findall(r"float\s+(\w+)\[4\];", st.group(1)) != ["p0", "p1", "p2"] or \
            "COMPILE_TIME_ASSERT(aeparams_size,sizeof(ae_params_t)==48);" not in pps:
        errs.append("%s: ae_params_t must be float p0[4], p1[4], p2[4], asserted 48 bytes" % PP)
    for alias, lane in (("u_mode", "u_ae0.x"), ("u_multiplier", "u_ae0.y"), ("u_lo", "u_ae0.z"),
                        ("u_hi", "u_ae0.w"), ("u_dt", "u_ae1.x"), ("u_up", "u_ae1.y"), ("u_down", "u_ae1.z"),
                        ("u_reset", "u_ae1.w"), ("u_view", "u_ae2")):
        if not re.search(r"#define\s+%s\s+%s\b" % (alias, re.escape(lane)), t[FRAG]):
            errs.append("%s: %s must alias %s" % (FRAG, alias, lane))
    ae = function(pp, "static qboolean PP_AutoExposureMeasure (GLuint src)", PP)
    aes = squash(ae)
    for lane, value in (("p0[1]", "AE_NonNegative(r_hdr_irisadaptation_multiplier.value)"),
                        ("p0[2]", "lo"), ("p0[3]", "hi"), ("p1[0]", "dt"),
                        ("p1[1]", "AE_NonNegative(r_hdr_irisadaptation_fade_up.value)"),
                        ("p1[2]", "AE_NonNegative(r_hdr_irisadaptation_fade_down.value)"),
                        ("p1[3]", "reset?1.0f:0.0f")):
        if "ae_params.%s=%s;" % (lane, value) not in aes:
            errs.append("%s: PP_AutoExposureMeasure must set ae_params.%s = %s" % (PP, lane, value))
    if "AE_Bounds(r_hdr_irisadaptation_minvalue.value,r_hdr_irisadaptation_maxvalue.value,&lo,&hi);" not in aes \
            or "reset=AE_Reset(realtime,ae_time,cl.worldmodel,ae_world,&dt);" not in aes:
        errs.append("%s: PP_AutoExposureMeasure must take its bounds from AE_Bounds and its step from AE_Reset" % PP)
    order = [aes.find(s) for s in ("R_SetBlend(false);",
                                   "PP_AutoExposureDraw(0.0f,ae_fbo[0],AE_LUM_SIZE,AE_LUM_SIZE);",
                                   "PP_AutoExposureDraw(1.0f,ae_fbo[i],AE_LUM_SIZE>>i,AE_LUM_SIZE>>i);",
                                   "R_BindTextureSlot(1,ae_exp_tex[ae_cur]);PP_AutoExposureDraw(2.0f,ae_exp_fbo[next],1,1);ae_cur=next;")]
    if min(order) < 0 or order != sorted(order) or "PP_AutoExposureDraw(3.0f" in aes:
        errs.append("%s: PP_AutoExposureMeasure must measure, reduce and adapt, unblended, and apply nothing" % PP)
    apply_ = squash(function(pp, "static void PP_AutoExposureApply (GLuint src, GLuint dst_fbo, int dst_w, int dst_h)", PP))
    if not re.search(r"R_SetBlend\(false\);.*R_BindTextureSlot\(0,src\);R_BindTextureSlot\(1,ae_exp_tex\[ae_cur\]\);"
                     r"PP_AutoExposureDraw\(3\.0f,dst_fbo,dst_w,dst_h\);", apply_) or "R_SetBlend(true)" in apply_:
        errs.append("%s: PP_AutoExposureApply must copy the scene (unit 0) times this frame's exposure (unit 1) "
                    "into the composite, unblended" % PP)
    if "R_SetBlendFunc(GL_ZERO,GL_SRC_COLOR)" in pps:
        errs.append("%s: the exposure is applied in the copy, never as a blend pass of its own" % PP)

    # spp_frag's multiply for the warp / blur copy, set for that draw alone.
    spp = squash(strip_comments(t[SPP]))
    i_mb = spp.find("color.rgb+=texture(scene,uv+vel*1.00).rgb*0.125;}")
    i_ae = spp.find("if(autoexposure!=0){color.rgb*=texelFetch(u_exposure,ivec2(0,0),0).r;}")
    i_bl = spp.find("if(u_bloom_strength>0.0){")
    if not (0 <= i_mb < i_ae < i_bl) or not re.search(r"#define\s+autoexposure\s+pp_i0\.y\b", t[SPP]) \
            or "FRAG_TEX(3)uniformhighpsampler2Du_exposure;" not in spp:
        errs.append("%s: spp_frag must multiply by u_exposure (unit 3, pp_i0.y) after the motion blur, "
                    "before the bloom and the tonemap" % SPP)
    blit = squash(function(pp, "static void PP_BlitWith3DEffects (GLuint src_tex, int w, int h, float warp, float blur, float scale,\n\t\t\t\t  GLuint exposure_tex)", PP))
    i_set = blit.find("pp_params.i0[1]=exposure_tex?1:0;")
    i_bind = blit.find("if(exposure_tex)R_BindTextureSlot(PP_EXPOSURE_UNIT,exposure_tex);")
    i_push = blit.find("PP_PushParams();")
    i_draw = blit.find("GL_ImmDraw(GL_QUADS);")
    if not (0 <= i_set < i_push < i_draw and 0 <= i_bind < i_push):
        errs.append("%s: PP_BlitWith3DEffects must set pp_i0.y and bind the exposure before its push and draw" % PP)
    endframe = squash(function(pp, "void GL_PostProcess_EndFrame (void)", PP))
    i_clr = endframe.find("pp_params.i0[1]=0;")
    if not (0 <= i_clr < endframe.find("PP_PushParams();")):
        errs.append("%s: EndFrame's pass must clear pp_i0.y before its push: it shares the shadow and must "
                    "not multiply again" % PP)
    if "R_ProgramSamplerUnit(pp_program,pp_loc_exposure,\"u_exposure\",PP_EXPOSURE_UNIT);" not in pps or \
            not re.search(r"#define\s+PP_EXPOSURE_UNIT\s+3\b", pp):
        errs.append("%s: u_exposure must be bound to unit PP_EXPOSURE_UNIT 3" % PP)
    if len(re.findall(r"pp_params\.i0\[1\]\s*=", strip_comments(pp))) != 2:
        errs.append("%s: only PP_BlitWith3DEffects and EndFrame may set pp_params.i0[1]" % PP)
    if (1 << (int(re.search(r"#define\s+AE_LEVELS\s+(\d+)", pp).group(1)) - 1)) != \
            int(re.search(r"#define\s+AE_LUM_SIZE\s+(\d+)", pp).group(1)) or \
            not re.search(r"#define\s+AE_LUM_SIZE\s+64\.0\b", t[FRAG]):
        errs.append("AE_LEVELS must reduce AE_LUM_SIZE to one texel, and the shader's AE_LUM_SIZE must be 64.0")

    # Off is off: one gate, and nothing allocated or drawn outside it.
    on = squash(function(pp, "static qboolean PP_AutoExposureOn (void)", PP))
    if "returnr_hdr_irisadaptation.integer&&PP_HDRActive()&&ae_prog&&!ae_failed;" not in on:
        errs.append("%s: PP_AutoExposureOn must need r_hdr_irisadaptation, r_hdr (PP_HDRActive) and the program" % PP)
    for fn in ("PP_AutoExposureMeasure", "PP_AutoExposureApply"):
        if len(re.findall(r"\b%s\s*\(" % fn, strip_comments(pp))) != 2:  # the definition and End3D's call
            errs.append("%s: %s must be called once, from End3D" % (PP, fn))
    if len(re.findall(r"\bPP_CreateAutoExposureTargets\s*\(", strip_comments(pp))) != 2:
        errs.append("%s: the targets must be made only inside PP_AutoExposureMeasure" % PP)
    end3d = squash(strip_comments(function(pp, "void GL_PostProcess_End3D (void)", PP)))
    i_dof = end3d.find("dof_done=PP_DofOn()&&PP_DofPass();")
    i_scene = end3d.find("scene_tex=dof_done?dof_tex:pp_color_tex;")
    i_meas = end3d.find("exposed=PP_AutoExposureOn()&&PP_AutoExposureMeasure(scene_tex);")
    i_warp = end3d.find("PP_BlitWith3DEffects(scene_tex,native_w,native_h,warp,blur,scale,exposed?ae_exp_tex[ae_cur]:0);")
    i_apply = end3d.find("}elseif(exposed)PP_AutoExposureApply(scene_tex,pp_native_fbo,native_w,native_h);else{")
    i_blit = end3d.find("R_BlitFramebuffer(0,0,pp_width,pp_height,0,0,native_w,native_h,")
    i_js = end3d.find("if(pp_js_display)PP_DiamondBloom();")
    if not (0 <= i_dof < i_scene < i_meas < i_warp < i_apply < i_blit < i_js):
        errs.append("%s: End3D must measure under PP_AutoExposureOn after the depth of field, then apply it in "
                    "the copy to the composite (the warp / blur pass, or PP_AutoExposureApply in place of the "
                    "blit), before the diamond bloom" % PP)
    shut = squash(function(pp, "void GL_PostProcess_Shutdown (void)", PP))
    if "PP_DeleteAutoExposureTargets();" not in shut or "R_DeleteProgram(ae_prog);" not in shut:
        errs.append("%s: Shutdown must free the auto exposure program and targets" % PP)

    # Menu and docs.
    menu = squash(t[MENU])
    if '{"AutoExposure",&r_hdr_irisadaptation,' not in menu or "ADV_AUTOEXPOSURE,ADV_ITEMS" not in menu:
        errs.append("%s: no Advanced Graphics row for r_hdr_irisadaptation" % MENU)
    usage = t[USAGE]
    sec = usage[usage.find("### Auto exposure"):]
    sec = sec[:sec.find("\n## ", 1) if "\n## " in sec[1:] else len(sec)]
    if not sec.startswith("### Auto exposure"):
        errs.append("%s: no `### Auto exposure` section" % USAGE)
    else:
        if "off by default" not in sec or not re.search(r"r_hdr_irisadaptation 1\b", sec):
            errs.append("%s: the auto exposure section must say it is off by default and how to turn it on" % USAGE)
        for name, default in FTEQW_DEFAULTS.items():
            if name != "r_hdr_irisadaptation" and \
                    not re.search(r"%s\s+%s(?![\d.])" % (re.escape(name), re.escape(default)), sec):
                errs.append("%s: the auto exposure section must list `%s %s`" % (USAGE, name, default))
        if "r_hdr 1" not in sec or "Advanced Graphics" not in sec:
            errs.append("%s: the auto exposure section must say it needs r_hdr 1 and where the menu row is" % USAGE)
    return errs


def open_conditionals(text):
    """The #if / #ifdef / #ifndef lines (an #else marked) still open at the
    end of text."""
    stack = []
    for line in text.split("\n"):
        m = re.match(r"\s*#\s*(if|ifdef|ifndef|else|elif|endif)\b(.*)", line)
        if not m:
            continue
        if m.group(1) in ("if", "ifdef", "ifndef"):
            stack.append(m.group(1) + m.group(2).split("/*")[0])
        elif m.group(1) == "endif":
            stack.pop()
        elif stack:
            stack[-1] = "else of " + stack[-1]
    return stack


def run_all(cc, cxx, td, t):
    files = {"exposure.inc": t[INC], "gl_exposure_math.h": t[MATH]}
    p = Proc(build(cc, td, "math", files, MATH_DRIVER, ["-x", "c", "-std=gnu11"]))
    errs = check_math(p)
    exe = build(cxx, td, "passes", {}, shader_source(t[FRAG], t[INC], t[PP]), ["-x", "c++", "-std=gnu++14", "-w"])
    errs += check_passes(exe)
    errs += check_pins(t)
    if errs:
        raise Fail("\n".join(errs))


MUTANTS = [
    (INC, "key inverted", "multiplier * AE_KEY / exp2 (logavg)", "multiplier / AE_KEY / exp2 (logavg)"),
    (INC, "key moved", "const float AE_KEY = 0.04;", "const float AE_KEY = 0.08;"),
    (INC, "target unbounded", "return clamp (multiplier * AE_KEY / exp2 (logavg), lo, hi);",
     "return multiplier * AE_KEY / exp2 (logavg);"),
    (INC, "target from the log", "exp2 (logavg)", "exp2 (-logavg)"),
    (INC, "fades swapped", "prev - down * dt, prev + up * dt", "prev - up * dt, prev + down * dt"),
    (INC, "fade per frame", "prev - down * dt, prev + up * dt", "prev - down, prev + up"),
    (INC, "step unbounded", "return clamp (clamp (target, prev - down * dt, prev + up * dt), lo, hi);",
     "return clamp (target, prev - down * dt, prev + up * dt);"),
    (INC, "step snaps", "return clamp (clamp (target, prev - down * dt, prev + up * dt), lo, hi);",
     "return clamp (target, lo, hi);"),
    (INC, "luma weights", "0.7152 * g", "0.5 * g"),
    (INC, "luma unfloored", "log2 (max (0.2126 * r + 0.7152 * g + 0.0722 * b, AE_FLOOR))",
     "log2 (0.2126 * r + 0.7152 * g + 0.0722 * b)"),
    (INC, "arithmetic mean", "return log2 (max (", "return (max ("),
    (MATH, "max below min", "h = (maxvalue > l) ? maxvalue : l;", "h = maxvalue;"),
    (MATH, "no ceiling", "\tif (h > AE_EXPOSURE_CEIL)\n\t\th = AE_EXPOSURE_CEIL;\n", ""),
    (MATH, "NaN rate", "if (!(v > 0.0f))", "if (v < 0.0f)"),
    (MATH, "rate uncapped", "return (v < AE_VALUE_CAP) ? v : AE_VALUE_CAP;", "return v;"),
    (MATH, "no gap snap", " || d >= AE_RESET)", ")"),
    (MATH, "no map snap", "last <= 0.0 || world != last_world ||", "last <= 0.0 ||"),
    (MATH, "no first snap", "if (last <= 0.0 || world", "if (world"),
    (MATH, "backwards clock", " || !(d >= 0.0)", ""),
    (FRAG, "view ignored", "vec2 org = u_view.xy + vec2(p) * cell;", "vec2 org = vec2(p) / AE_LUM_SIZE;"),
    (FRAG, "three taps", "+ texelFetch(u_src, q + ivec2(0, 1), 0).r ", ""),
    (FRAG, "one tap per texel", "for (int x = 0; x < 4; x++)", "for (int x = 0; x < 1; x++)"),
    (FRAG, "reset inverted", "(u_reset > 0.5) ? target", "(u_reset < 0.5) ? target"),
    (FRAG, "apply unexposed", "fragColor = vec4(c.rgb * e, c.a);", "fragColor = vec4(c.rgb, c.a);"),
    (FRAG, "apply alpha 1", "fragColor = vec4(c.rgb * e, c.a);", "fragColor = vec4(c.rgb * e, 1.0);"),
    (FRAG, "apply not scaled", "clamp(ivec2(v_uv * vec2(size)), ivec2(0), size - 1), 0);",
     "clamp(ivec2(gl_FragCoord.xy), ivec2(0), size - 1), 0);"),
    (FRAG, "apply last frame's", "float e = texelFetch(u_prev, ivec2(0, 0), 0).r;\n        fragColor",
     "float e = texelFetch(u_src, ivec2(0, 0), 0).r;\n        fragColor"),
    (FRAG, "prev ignored", "AE_Step(texelFetch(u_prev, ivec2(0, 0), 0).r,", "AE_Step(1.0,"),
    (PP, "fade_up default", '"r_hdr_irisadaptation_fade_up", "0.1"', '"r_hdr_irisadaptation_fade_up", "0.5"'),
    (PP, "on without r_hdr", "return r_hdr_irisadaptation.integer && PP_HDRActive () && ae_prog && !ae_failed;",
     "return r_hdr_irisadaptation.integer && ae_prog && !ae_failed;"),
    (PP, "measured after the copy",
     "\texposed = PP_AutoExposureOn () && PP_AutoExposureMeasure (scene_tex);\n\n\t/* Bind composite FBO",
     "\texposed = false;\n\n\t/* Bind composite FBO"),
    (PP, "warp copy unexposed", "\t\t\t\t     exposed ? ae_exp_tex[ae_cur] : 0);", "\t\t\t\t     0);"),
    (PP, "blit kept", "\telse if (exposed)\n\t\tPP_AutoExposureApply (scene_tex, pp_native_fbo, native_w, native_h);\n", ""),
    (PP, "flag left set", "\tpp_params.i0[1] = 0;\t\t\t/* autoexposure */\n", ""),
    (PP, "exposure not bound", "\tif (exposure_tex)\n\t\tR_BindTextureSlot (PP_EXPOSURE_UNIT, exposure_tex);\n", ""),
    (PP, "unit clash", "#define PP_EXPOSURE_UNIT\t3", "#define PP_EXPOSURE_UNIT\t2"),
    (SPP, "spp unexposed", "color.rgb *= texelFetch(u_exposure, ivec2(0, 0), 0).r;", "color.rgb *= 1.0;"),
    (SPP, "spp after the tonemap",
     "    if (autoexposure != 0) {\n        color.rgb *= texelFetch(u_exposure, ivec2(0, 0), 0).r;\n    }\n",
     ""),
    (PP, "multiplier unsanitized", "ae_params.p0[1] = AE_NonNegative (r_hdr_irisadaptation_multiplier.value);",
     "ae_params.p0[1] = r_hdr_irisadaptation_multiplier.value;"),
]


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
            sys.exit("FAIL: auto exposure (#1304 P1):\n" + str(f))
        if "--no-mutants" in sys.argv:
            print("PASS auto exposure (#1304 P1), mutants skipped")
            return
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
    print("PASS auto exposure (#1304 P1): the target and the fade match FTEQW's R_UpdateHDR and do not depend on "
          "the frame rate; the inputs are sanitized; the shader's passes measure a frame's geometric mean, "
          "ignore what is outside the 3D view and follow FTEQW through a walk; the wiring, menu and USAGE are "
          "pinned; %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
