#!/usr/bin/env python3
"""Realtime lights come out of the entity lump as light.exe lit the map (GitHub #158, slice 1).

engine/h2shared/r_rtlights_parse.c turns a map's entity lump into the point
lights its light compiler baked, so the realtime path can start from the
baked look (docs/design/realtime-lighting.md).  It has no engine dependency,
so it is compiled here verbatim, with a small driver, and checked three ways:

  rules      hand-written lumps, one per rule, with the expected lights
             written out: classname prefix, default 300, the lightvalue
             quirk (first light* key, an exact "light" first), switchable
             styles from 32, MatchTargets, spotlights toward a target or along
             mangle with light.exe's half-angle, _color in both scales,
             jsh2color's torch orange only with a .lit, negative lights, the
             worldspawn summary, surface-light templates skipped, wait and
             delay ignored, a bad style, the tokenizer's comments and quotes,
             and the cap
  contrib    RTL_Contribution against ltface.c's SingleLightFace worked by
             hand: distance, the (1 - s) + s cos angle term, behind the face,
             out of reach, inside and outside a spot cone, a dark light
  oracle     an independent Python reading of the same rules against the C,
             on 400 seeded random lumps that mix every key the parser reads
             with ones it must not, in shuffled orders -- and, when
             HEXEN2_BASEDIR points at a retail install, on every map in its
             data1 paks

The engine side is pinned too: gl_rtlights.c drops lights whose origin is in
solid as light.exe's TestLine judged it (a point within 0.1 behind a plane is
in front -- lifted and run on a one-plane tree), R_Init / R_NewMap call it,
r_rtlights_show defaults to 0, and both files build for GL and never for
WEBSOFT. The GL/GLES frame traces exercise the debug pass in draw order.

Every check is then mutated and must fail.

    python3 tools/test_rtlights_parse.py
"""
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PARSE_C = "engine/h2shared/r_rtlights_parse.c"
HDR = "engine/h2shared/r_rtlights.h"
GLUE = "engine/h2shared/gl_rtlights.c"
RMISC = "engine/hexen2/gl_rmisc.c"
CMAKE = "engine/CMakeLists.txt"
MODEL_C = "engine/h2shared/gl_model.c"

DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r_rtlights.h"

static rtlight_t lights[RTL_MAX_LIGHTS];

static char *slurp (FILE *f)
{
	size_t cap = 1 << 16, len = 0, r;
	char *b = malloc (cap);
	while ((r = fread (b + len, 1, cap - len - 1, f)) > 0)
	{
		len += r;
		if (len + 1 >= cap) b = realloc (b, cap *= 2);
	}
	b[len] = 0;
	return b;
}

int main (int argc, char **argv)
{
	if (argc > 1 && !strcmp (argv[1], "contrib"))
	{
		rtlight_t l;
		float p[3], n[3];
		memset (&l, 0, sizeof(l));
		while (scanf ("%f %f %f %f %f %d %d %f %f %f %f %f %f %f %f %f %f %f %f",
			      &l.origin[0], &l.origin[1], &l.origin[2], &l.light,
			      &l.anglescale, &l.flags, &l.formula, &l.atten, &l.radius,
			      &l.spotdir[0], &l.spotdir[1],
			      &l.spotdir[2], &l.spotcos, &p[0], &p[1], &p[2],
			      &n[0], &n[1], &n[2]) == 19)
		{
			printf ("%.4f\n", RTL_Contribution (&l, p, n));
		}
		return 0;
	}
	{
		int lit = argc > 1 ? atoi (argv[1]) : 0;
		int max = argc > 2 ? atoi (argv[2]) : RTL_MAX_LIGHTS;
		char *ents = slurp (stdin);
		rtworld_t w;
		int i, n;
		if (argc > 1 && (!strcmp (argv[1], "file") || !strcmp (argv[1], "sidecar-only")))
		{
			RTL_ParseEntities (!strcmp (argv[1], "sidecar-only") ? NULL :
					   "{ \"classname\" \"worldspawn\" \"light\" \"42\" }\n"
					   "{ \"classname\" \"light\" \"light\" \"99\" }", 0, lights, max, &w);
			RTL_ImportLights (ents, lights, max, &w);
			n = w.numlights;
		}
		else
			n = RTL_ParseEntities (ents, lit, lights, max, &w);
		printf ("W %d %d %d %d %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %d %d\n",
			n, w.numentities, w.overflow, w.flags, w.numsuns, w.minlight,
			w.minlight_color[0], w.minlight_color[1], w.minlight_color[2],
			w.sunlight, w.sun_color[0], w.sun_color[1], w.sun_color[2],
			w.sun_dir[0], w.sun_dir[1], w.sun_dir[2], w.sun_anglescale, w.badrows, w.firstbad);
		for (i = 0; i < n; i++)
		{
			const rtlight_t *l = &lights[i];
			printf ("L %d %s %.4f %.4f %.4f %.4f %.4f %d %d %.4f %.4f %.4f "
				"%.4f %.4f %.4f %.5f %.4f %d %.4f %.4f %.4f %.4f %.4f\n",
				l->entnum, l->classname[0] ? l->classname : "-",
				l->origin[0], l->origin[1], l->origin[2], l->light, l->radius,
				l->style, l->flags, l->color[0], l->color[1], l->color[2],
				l->spotdir[0], l->spotdir[1], l->spotdir[2], l->spotcos,
				l->anglescale, l->formula, l->atten, l->corona, l->coronasize,
				l->fademin, l->fademax);
		}
	}
	return 0;
}
"""

FIELDS = ["entnum", "classname", "ox", "oy", "oz", "light", "radius", "style", "flags",
          "r", "g", "b", "sx", "sy", "sz", "spotcos", "anglescale", "formula", "atten",
          "corona", "coronasize", "fademin", "fademax"]
WFIELDS = ["n", "numentities", "overflow", "flags", "numsuns", "minlight", "mr", "mg", "mb",
           "sunlight", "sr", "sg", "sb", "dx", "dy", "dz", "sas", "badrows", "firstbad"]

SPOT, COLORED, TORCH, DARK, NOSHADOW = 1, 2, 4, 8, 32
RTW_SUN, RTW_MINLIGHT, RTW_EXTRAS, RTW_MODERN = 1, 2, 4, 8
RTW_TRUNCATED = 16
RTW_STYLE_OVERFLOW = 32
MAXR = 4096.0


class Fail(Exception):
    pass


def read(rel):
    p = ROOT / rel
    return p.read_text(errors="replace") if p.exists() else ""


def build(cc, src, td, werror=True):
    d = Path(td)
    (d / "r_rtlights.h").write_text(read(HDR))
    (d / "parse.c").write_text(src)
    (d / "driver.c").write_text(DRIVER)
    exe = d / "rtl"
    warn = ["-Wall", "-Wextra", "-Werror"] if werror else ["-w"]
    r = subprocess.run([cc, "-std=c99", "-O2", "-ffast-math"] + warn + ["-I", str(d),
                        "-o", str(exe), str(d / "parse.c"), str(d / "driver.c"), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr)
    return exe


def run_parse(exe, ents, lit=0, maxl=None):
    args = [str(exe), str(lit)] + ([str(maxl)] if maxl is not None else [])
    r = subprocess.run(args, input=ents.encode("latin1"), capture_output=True, timeout=30)
    if r.returncode:
        raise Fail("driver crashed (%d) on:\n%s" % (r.returncode, ents[:400]))
    world, lights = None, []
    for line in r.stdout.decode("latin1").splitlines():
        t = line.split()
        if t[0] == "W":
            world = dict(zip(WFIELDS, [float(x) for x in t[1:]]))
        else:
            vals = t[1:]
            d = dict(zip(FIELDS, vals))
            for k in FIELDS:
                if k != "classname":
                    d[k] = float(d[k])
            lights.append(d)
    return world, lights


def close(a, b, tol=2e-3):
    return abs(a - b) <= tol * max(1.0, abs(b))


# --------------------------------------------------------------- the rules
def ent(*pairs):
    return "{\n" + "".join('"%s" "%s"\n' % kv for kv in pairs) + "}\n"


WORLD = ent(("classname", "worldspawn"), ("wad", "gfx.wad"))


def expect(name, got, **want):
    for k, v in want.items():
        if k not in got:
            raise Fail("%s: no field %s" % (name, k))
        g = got[k]
        if isinstance(v, str):
            if g != v:
                raise Fail("%s: %s is %r, want %r" % (name, k, g, v))
        elif not close(g, v):
            raise Fail("%s: %s is %s, want %s" % (name, k, g, v))


def check_rules(exe):
    w, lights = run_parse(exe, ent(("classname", "worldspawn"), ("_sunlight", "nan"),
                              ("_minlight", "1e50"), ("_bounce", "inf"))
                          + ent(("classname", "light"), ("origin", "1 2 3"),
                                ("origin", "4 inf 6"), ("_color", "nan 0 1"),
                                ("light", "-inf"), ("_corona", "1e50"),
                                ("mangle", "0 0 nan"), ("wait", "inf")))
    expect("nonfinite world lighting", w, sunlight=0, minlight=0, flags=RTW_MODERN)
    expect("nonfinite lamp fields", lights[0], ox=1, oy=2, oz=3, flags=0,
           light=300, radius=300, r=1, g=1, b=1, corona=0)

    w, lights = run_parse(exe, WORLD + ent(("classname", "light"), ("_light", "300"),
                                          ("style", "4294967297"), ("delay", "-4294967294"),
                                          ("pflags", "4294967298")))
    expect("oversized integers cannot select real light settings", lights[0],
           style=0, formula=0, corona=0)

    rows = ('# lightmaps 0\r\n// comment\n1 2\n'
            ' !1 2 3 420 .2 .4 .8 7 "cube name" .6 0 0 0 .3 0 1 1 2\r\n'
            '1 2 3 nan\n0 0 0 12 1 1 1 256\ninf 0 0 100\n4 5 6 120')
    w, lights = run_parse(exe, rows, "file")
    expect("mixed file", w, n=2, minlight=42, badrows=4, firstbad=3)
    expect("extended", lights[0], entnum=4, flags=COLORED | NOSHADOW, ox=1, radius=420,
           r=.2, g=.4, b=.8, style=7, corona=.6, coronasize=.3)
    expect("short", lights[1], flags=COLORED, ox=4, light=120, r=1, g=1, b=1, style=0)
    w, lights = run_parse(exe, rows, "file", 1)
    expect("file cap", w, n=1, overflow=1)
    w, lights = run_parse(exe, "invalid\n0 0 0 -1", "file")
    expect("entity fallback", lights[0], light=99)
    expect("diagnose fallback", w, badrows=2, firstbad=1)
    w, _ = run_parse(exe, " \t\r\n  // comment\n # directive\n/* comment */", "file")
    expect("non-records", w, badrows=0, firstbad=0)
    for space in ("\v", "\f"):
        rows = space + "\n" + space + "!1 2 3 80" + space + "# lamp\n"
        w, lights = run_parse(exe, rows, "file")
        expect("blank row and inline comment after %r" % space, w, n=1, badrows=0)
        expect("indented shadow marker", lights[0], entnum=2, flags=COLORED | NOSHADOW, radius=80)
    w, lights = run_parse(exe, "1 2 3 400", "sidecar-only")
    expect("sidecar without a BSP entity lump", w, n=1, numentities=0, minlight=0)
    expect("standalone sidecar light", lights[0], radius=400)
    w, _ = run_parse(exe, "invalid", "sidecar-only")
    expect("no BSP fallback lights", w, n=0, numentities=0, badrows=1)

    rows = ('1 2 3 40 /* disabled\r\n4 5 6 90\r\n*/ 7 8 9 60\n'
            '// /* ignored\n1 2 3 70 1 1 1 0 "/*" .5\n'
            '/* same row */ invalid\n/*\n1 2 3 80')
    w, lights = run_parse(exe, rows, "file")
    expect("block comments preserve physical lines", w, n=3, badrows=1, firstbad=6)
    expect("before comment", lights[0], entnum=1, radius=40)
    expect("after comment", lights[1], entnum=3, radius=60)
    expect("quoted delimiter", lights[2], entnum=5, radius=70, corona=.5)
    rows = ('1 2 3 80 # wall light\n'
            '1 2 3 90 1 1 1 0 "#cube" .5 # fov=60\n'
            '1 2 3 100 1 1 1 0 fov=45 # fov=0\n')
    w, lights = run_parse(exe, rows, "file")
    expect("inline hash comments", w, n=3, badrows=0)
    expect("comment after radius", lights[0], radius=80)
    expect("quoted hash is data", lights[1], corona=.5, flags=COLORED)
    expect("comment cannot override cone", lights[2], flags=COLORED | SPOT)
    bom = "\xef\xbb\xbf"  # run_parse passes bytes through Latin-1
    w, lights = run_parse(exe, bom + "!1 2 3 420\r\ninvalid", "file")
    expect("UTF-8 signature", w, n=1, badrows=1, firstbad=2)
    expect("first row survives", lights[0], entnum=1, flags=COLORED | NOSHADOW, radius=420)
    w, lights = run_parse(exe, bom, "file")
    expect("signature alone", w, badrows=0, firstbad=0)
    expect("empty sidecar keeps entity light", lights[0], light=99)
    normal = '1 2 3 42 1 1 1 0 "" 0 0 0 0 1 0 1 1 1'
    w, lights = run_parse(exe, normal, "file")
    expect("normal mode only", w, n=0, badrows=0)
    w, lights = run_parse(exe, normal + ' fov=180\n' + normal + ' fademin=50 fademax=10', "file")
    expect("invalid normal-only rows", w, badrows=2, firstbad=1)
    expect("invalid modes cannot suppress entity fallback", lights[0], light=99)
    w, lights = run_parse(exe, '1 2 3 42 1 1 1 0 "unfinished\n'
                          '1 2 3 42 1 1 1 0 "fov=60\n'
                          '4 5 6 120 // "ignored\n', "file")
    expect("unterminated fields stay on their rows", w, n=1, badrows=2, firstbad=1)
    expect("quote in comment is harmless", lights[0], entnum=3, radius=120)
    w, lights = run_parse(exe, '1 2 3 "42', "file")
    expect("truncated radius keeps entity fallback", lights[0], light=99)
    radius = "0" * 1021 + "80"
    w, lights = run_parse(exe, "1 2 3 " + radius, "file")
    expect("largest complete radius token", lights[0], radius=80)
    rows = ['1 2 3 ' + radius + 'x',
            '1 2 3 80 1 1 1 0 "fov=' + '0' * 1017 + '45x"',
            '1 2 3 80 1 1 1 0 fademax=' + '0' * 1013 + '90x']
    w, lights = run_parse(exe, "\n".join(rows), "file")
    expect("numeric suffixes beyond token buffer", w, badrows=3, firstbad=1)
    expect("oversized numbers preserve BSP fallback", lights[0], light=99)
    rows = ['1 2 3 42 1 1 1 255.000001', normal[:-1] + '1.99999999',
            normal[:-1] + '8388608.25']
    w, lights = run_parse(exe, "\n".join(rows), "file")
    expect("fractional styles and masks before float rounding", w, badrows=3, firstbad=1)
    expect("fractional mode cannot suppress BSP fallback", lights[0], light=99)
    _, lights = run_parse(exe, '1 2 3 42 1 1 1 255.0 "" 0 0 0 0 1 0 1 1 2e0', "file")
    expect("integral decimal style and exponential mode", lights[0], style=255, radius=42)
    row = '1 2 3 420 1 .5 .25 3 "" 0 30 90 15 .25 0 1 1 2 nearclip=4 fov='
    _, cones = run_parse(exe, row + '45 fov=0\n' + row + '0 fov=60', "file")
    expect("last fov clears cone", cones[0], flags=COLORED, spotcos=0, sx=0, sy=0, sz=0)
    expect("last fov enables cone", cones[1], flags=COLORED | SPOT, spotcos=math.sqrt(.75))
    w, lights = run_parse(exe, "\n".join(row + v for v in
                          ("nan", "180", "60bad", "-10", "60", "0")), "file")
    expect("valid cones only", w, n=2)
    expect("FTE pitch down, yaw left", lights[0], flags=COLORED | SPOT,
           sx=0, sy=math.sqrt(.75), sz=-.5, spotcos=math.sqrt(.75))
    expect("zero fov is omnidirectional", lights[1], flags=COLORED)
    w, lights = run_parse(exe, row + '45 "fademax=200" "fademin=50"\n'
                          + row + '0 fademin=30 fademax=10\n' + row + '0 fademax=nan', "file")
    expect("valid range only", w, n=1)
    expect("fade after cone", lights[0], flags=COLORED | SPOT, fademin=50, fademax=200)
    # R_SaveRTLights_f writes fades even when it omits the extended columns.
    base = '1 2 3 420 1 .5 .25 3'
    fade = ' "fademin=50" "fademax=200"'
    w, lights = run_parse(exe, base + fade + '\n' + base + ' "env=a" .6 30 90 0' + fade, "file")
    expect("both compact layouts", w, n=2)
    expect("after style", lights[0], style=3, corona=0, fademin=50, fademax=200)
    expect("after roll", lights[1], corona=.6, coronasize=.25, fademin=50, fademax=200)
    w, lights = run_parse(exe, base + ' "fov=60"' + fade + '\n'
                          + base + ' "" .6 30 90 0 fov=90\n'
                          + base + ' fov=180', "file")
    expect("compact cones reject invalid angles", w, n=2)
    expect("cone after style", lights[0], flags=COLORED | SPOT, sx=1,
           spotcos=math.sqrt(.75), fademin=50, fademax=200)
    expect("cone after roll", lights[1], flags=COLORED | SPOT, corona=.6,
           sy=math.sqrt(.75), sz=-.5, spotcos=math.sqrt(.5))
    # FTE writes flags and cubemap rotation before the cone, custom style
    # before fades. Unsupported effects must not swallow the light.
    for option in ("nostencil=1", "crepuscular=1", "ortho=1",
                   "rotx=2 roty=3 rotz=4", '"stylestring=abc"'):
        w, lights = run_parse(exe, base + ' ' + option + fade + '\n'
                              + base + ' "" .6 30 90 0 ' + option + ' fov=60', "file")
        expect(option, w, n=2)
        expect(option, lights[0], fademin=50, fademax=200)
        expect(option, lights[1], flags=COLORED | SPOT, corona=.6, spotcos=math.sqrt(.75))

    # classname prefix, case-sensitive, and the default intensity
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "light"), ("origin", "1 2 3"))
                     + ent(("classname", "light"), ("light", "0"), ("origin", "0 0 0"))
                     + ent(("classname", "light_torch_castle"), ("light", "200"), ("origin", "0 0 0"))
                     + ent(("classname", "lightning_bolt"), ("origin", "0 0 0"))
                     + ent(("classname", "info_light"), ("light", "200"), ("origin", "0 0 0"))
                     + ent(("classname", "Light"), ("light", "200"), ("origin", "0 0 0")))
    if [l["classname"] for l in L] != ["light", "light", "light_torch_castle", "lightning_bolt"]:
        raise Fail("classname prefix: got %r" % [l["classname"] for l in L])
    expect("missing light key", L[0], light=300, radius=300, ox=1, oy=2, oz=3, entnum=1)
    expect("light 0", L[1], light=300)
    expect("torch", L[2], light=200, r=1, g=1, b=1, flags=0)
    expect("world", w, n=4, numentities=7, overflow=0, flags=0)

    # Don't mark invisible fill lights; explicit keys override class and flags.
    expect("fill", L[0], corona=0)
    expect("torch flare", L[2], corona=1, coronasize=.25)
    _, flares = run_parse(exe, WORLD
                          + ent(("classname", "light"), ("pflags", "3"))
                          + ent(("classname", "light_globe"), ("pflags", "2"), ("_corona", "0"))
                          + ent(("classname", "light"), ("_corona", ".6"), ("_coronasize", ".4"))
                          + ent(("classname", "light"), ("_coronasize", ".2"))
                          + ent(("classname", "light"), ("pflags", "1")))
    expect("no shadows with a flare", flares[0], flags=NOSHADOW, corona=1)
    expect("explicit off leaves shadows enabled", flares[1], flags=0, corona=0)
    expect("no shadows without a flare", flares[4], flags=NOSHADOW, corona=0)
    expect("custom flare", flares[2], corona=.6, coronasize=.4)
    expect("size alone is not a source", flares[3], corona=0)

    # light.exe's lightvalue quirk: an exact "light" wins, then the FIRST
    # other light* key; and the retail thunderstorm's wait / delay are
    # gamecode fields, not falloff
    w, L = run_parse(exe, WORLD
                     + ent(("lightvalue1", "12"), ("light", "500"), ("wait", "100"), ("classname", "light_thunderstorm"))
                     + ent(("classname", "light"), ("lightvalue2", "11"))
                     + ent(("classname", "light"), ("lightvalue1", "7"), ("lightvalue2", "11"))
                     + ent(("classname", "light"), ("light", "180"), ("lightvalue1", "9"), ("delay", "1")))
    expect("light.exe dialect", w, flags=0)
    for i, v in enumerate([500, 11, 7, 180]):
        expect("intensity key %d" % i, L[i], light=v, formula=0, atten=1)
    expect("thunderstorm reach", L[0], radius=500)
    expect("statue2's delay", L[3], radius=180)

    # the modern dialect: any '_' key anywhere; then only "light" / "_light"
    # set intensity, and wait, delay, _falloff, _sun mean what tyrlite and
    # ericw-tools say
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_tb_mod", "x"))
                     + ent(("classname", "light"), ("lightvalue2", "11"))
                     + ent(("classname", "light"), ("lightvalue1", "5"), ("_light", "250"))
                     + ent(("classname", "light"), ("light", "180"), ("_light", "250"))
                     + ent(("classname", "light"), ("light", "300"), ("wait", "2"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "1"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "2"), ("wait", "0.5"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "3"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "4"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "5"))
                     + ent(("classname", "light"), ("light", "300"), ("delay", "9"), ("wait", "-1"))
                     + ent(("classname", "light"), ("light", "200"), ("_falloff", "400"))
                     + ent(("classname", "light"), ("light", "200"), ("_falloff", "400"), ("delay", "2"))
                     + ent(("classname", "light"), ("light", "1.5"), ("delay", "5")))
    expect("modern dialect", w, flags=RTW_MODERN)
    expect("modern ignores lightvalue", L[0], light=300)
    expect("modern _light", L[1], light=250)
    expect("modern light beats _light", L[2], light=180)
    expect("wait scales distance", L[3], formula=0, atten=2, radius=150)
    expect("delay 1, capped", L[4], formula=1, atten=1, radius=min(MAXR, 64 * 300))
    expect("delay 2 with wait", L[5], formula=2, atten=0.5, radius=min(MAXR, math.sqrt(8192 * 300) / 0.5))
    expect("delay 3", L[6], formula=3, radius=MAXR)
    expect("delay 4 is linear", L[7], formula=0, radius=300)
    expect("delay 5", L[8], formula=5, radius=math.sqrt(8192 * 300) - 128)
    expect("unknown delay, bad wait", L[9], formula=0, atten=1, radius=300)
    expect("_falloff", L[10], formula=0, atten=0.5, radius=400)
    expect("_falloff is linear only", L[11], formula=2, atten=1)
    expect("delay 5 short of a step", L[12], formula=5, radius=0)
    w, L = run_parse(exe, WORLD + ent(("classname", "light"), ("delay", "1")) + ent(("classname", "light"), ("_x", "1")))
    expect("the dialect is the whole lump's", L[0], formula=1)

    # switchable styles: one per distinct targetname, from 32, lights only,
    # and only for a light with no style of its own
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "func_door"), ("targetname", "door"))
                     + ent(("classname", "light"), ("targetname", "a"))
                     + ent(("classname", "light"), ("targetname", "b"))
                     + ent(("classname", "light"), ("targetname", "a"))
                     + ent(("classname", "light"), ("targetname", "c"), ("style", "5"))
                     + ent(("classname", "light"), ("targetname", "d"))
                     + ent(("classname", "light"), ("style", "300")))
    for i, v in enumerate([32, 33, 32, 5, 34, 0]):
        expect("switch style %d" % i, L[i], style=v)

    switches = WORLD + "".join(ent(("classname", "light"), ("targetname", str(i)))
                                for i in range(224))
    switches += ent(("classname", "light"), ("targetname", "0"))
    w, L = run_parse(exe, switches)
    expect("full switch table can reuse a name", w, flags=0)
    expect("last automatic style", L[223], style=255)
    expect("reused style", L[224], style=32)
    w, L = run_parse(exe, switches + ent(("classname", "light"), ("targetname", "extra")))
    expect("switch exhaustion is not light overflow", w, flags=RTW_STYLE_OVERFLOW, overflow=0)
    expect("no style wraparound", L[225], style=0)

    # MatchTargets: a light takes the style of the first entity its target
    # names, when that one has one; and it becomes a spotlight toward it
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "info_null"), ("targetname", "x"), ("style", "7"), ("origin", "100 0 0"))
                     + ent(("classname", "info_null"), ("targetname", "x"), ("style", "9"), ("origin", "0 100 0"))
                     + ent(("classname", "light"), ("target", "x"), ("origin", "0 0 0"))
                     + ent(("classname", "info_null"), ("targetname", "y"), ("origin", "0 0 -50"))
                     + ent(("classname", "light"), ("target", "y"), ("style", "3"), ("angle", "60"), ("origin", "0 0 0"))
                     + ent(("classname", "light"), ("target", "nobody"), ("origin", "0 0 0")))
    expect("target style", L[0], style=7, flags=SPOT, sx=1, sy=0, sz=0,
           spotcos=math.cos(math.radians(20)))
    expect("target with no style", L[1], style=3, flags=SPOT, sx=0, sy=0, sz=-1,
           spotcos=math.cos(math.radians(30)))
    expect("unmatched target", L[2], style=0, flags=0, spotcos=0)
    prefix = "shared_target_" * 4
    _, lights = run_parse(exe, WORLD
                          + ent(("classname", "light"), ("targetname", prefix + "a"), ("origin", "10 0 0"))
                          + ent(("classname", "light"), ("targetname", prefix + "b"), ("origin", "0 10 0"))
                          + ent(("classname", "light"), ("target", prefix + "b")))
    expect("first long switch", lights[0], style=32)
    expect("distinct long switch", lights[1], style=33)
    expect("target suffix selects style and direction", lights[2], style=33, flags=SPOT, sx=0, sy=1)
    _, chain = run_parse(exe, WORLD
                         + ent(("classname", "info_null"), ("targetname", "source"), ("style", "9"))
                         + ent(("classname", "info_null"), ("targetname", "relay"),
                               ("target", "source"), ("origin", "0 0 10"))
                         + ent(("classname", "light"), ("target", "relay")))
    expect("relay passes style but supplies its own aim", chain[0], style=9, flags=SPOT, sz=1)
    same = (("classname", "light"), ("origin", "1 2 3"), ("target", "here"))
    _, lights = run_parse(exe, WORLD
                          + ent(("classname", "info_null"), ("targetname", "here"),
                                ("origin", "1 2 3"), ("style", "7"))
                          + ent(*same) + ent(*same, ("mangle", "90 0 0")))
    expect("coincident target retains style but no cone", lights[0], style=7, flags=0)
    expect("coincident target uses angles", lights[1], style=7, flags=SPOT, sx=0, sy=1, sz=0)
    for start, end in (("-2e38 0 0", "2e38 0 0"), ("0 0 0", "1e-30 0 0")):
        _, lights = run_parse(exe, WORLD
                              + ent(("classname", "info_null"), ("targetname", "aim"), ("origin", end))
                              + ent(("classname", "light"), ("target", "aim"), ("origin", start)))
        expect("unit direction across float range", lights[0], flags=SPOT, sx=1, sy=0, sz=0)

    # mangle (tyrlite / ericw-tools), only without a matched target
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "light"), ("mangle", "90 -45 0"), ("angle", "30"))
                     + ent(("classname", "info_null"), ("targetname", "t"), ("origin", "10 0 0"))
                     + ent(("classname", "light"), ("mangle", "90 -45 0"), ("target", "t")))
    s = math.sqrt(0.5)
    expect("mangle spot", L[0], flags=SPOT, sx=0, sy=s, sz=-s, spotcos=math.cos(math.radians(15)))
    expect("target beats mangle", L[1], flags=SPOT, sx=1, sy=0, sz=0)

    # colour
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "light"), ("_color", "255 128 0"))
                     + ent(("classname", "light"), ("_color", "1 0.5 0.25"))
                     + ent(("classname", "light"), ("color", "255 0 0"))
                     + ent(("classname", "light_flame_large_yellow"))
                     + ent(("classname", "light_gem"))
                     + ent(("classname", "light_torch_rome"), ("_color", "0 0 255"))
                     + ent(("classname", "light_globe")), lit=1)
    expect("_color 0..255", L[0], r=1, g=128 / 255, b=0, flags=COLORED)
    expect("_color 0..1", L[1], r=1, g=0.5, b=0.25, flags=COLORED)
    expect("color is not _color", L[2], r=1, g=1, b=1, flags=0)
    expect("flame orange with a .lit", L[3], r=1, g=128 / 255, b=64 / 255, flags=TORCH)
    expect("gem orange with a .lit", L[4], r=1, g=128 / 255, b=64 / 255, flags=TORCH)
    expect("_color beats the table", L[5], r=0, g=0, b=1, flags=COLORED)
    expect("globe is not in the table", L[6], r=1, g=1, b=1, flags=0)
    w, L = run_parse(exe, WORLD + ent(("classname", "light_flame_large_yellow")), lit=0)
    expect("flame white without a .lit", L[0], r=1, g=1, b=1, flags=0)

    # dark lights, wait and delay ignored, anglescale
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_anglescale", "1"))
                     + ent(("classname", "light"), ("light", "-200"))
                     + ent(("classname", "light"), ("light", "300"), ("wait", "100"), ("delay", "2"))
                     + ent(("classname", "light"), ("_anglescale", "0.25"))
                     + ent(("classname", "light"), ("_anglesense", "7")))
    expect("dark", L[0], light=-200, radius=200, flags=DARK, anglescale=1)
    expect("wait and delay read in a modern lump", L[1], light=300, formula=2, atten=100,
           radius=math.sqrt(8192 * 300) / 100)
    expect("_anglescale", L[2], anglescale=0.25)
    expect("_anglesense clamped", L[3], anglescale=1)
    w, L = run_parse(exe, WORLD + ent(("classname", "light")))
    expect("light.exe scalecos", L[0], anglescale=0.5)

    # ericw-tools _sun lights
    w, L = run_parse(exe, WORLD
                     + ent(("classname", "light"), ("_sun", "1"), ("light", "150"), ("mangle", "90 -30 0"), ("_color", "0 255 0"))
                     + ent(("classname", "light"), ("_sun", "1"), ("light", "99"))
                     + ent(("classname", "light"), ("_sun", "0")))
    expect("_sun light", w, n=1, numsuns=2, flags=RTW_SUN | RTW_MODERN, sunlight=150, sr=0, sg=1, sb=0,
           dx=0, dy=math.cos(math.radians(-30)), dz=math.sin(math.radians(-30)))
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_sunlight", "80"))
                     + ent(("classname", "light"), ("_sun", "1"), ("light", "150")))
    expect("worldspawn sun first", w, n=0, numsuns=1, sunlight=80, dz=-1, sas=0.5)
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_anglescale", "0.2"))
                     + ent(("classname", "light"), ("_sun", "1"), ("light", "150"), ("_anglescale", "0.9")))
    expect("a _sun light's own _anglescale is the sun's", w, sunlight=150, sas=0.9)
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_anglescale", "0.2"))
                     + ent(("classname", "light"), ("_sun", "1"), ("light", "150")))
    expect("else worldspawn's", w, sunlight=150, sas=0.2)
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_sunlight", "80"), ("_anglesense", "3")))
    expect("clamped", w, sunlight=80, sas=1)
    w, L = run_parse(exe, WORLD + ent(("classname", "light"), ("_sun", "1"), ("light", "150")))
    expect("_sun alone makes the lump modern; no aim is straight down", w, n=0, numsuns=1,
           sunlight=150, flags=RTW_SUN | RTW_MODERN, dx=0, dy=0, dz=-1)
    target = ent(("classname", "info_null"), ("targetname", "here"), ("origin", "1 2 3"))
    sun = (("classname", "light"), ("_sun", "1"), ("origin", "1 2 3"), ("target", "here"))
    w, _ = run_parse(exe, WORLD + target + ent(*sun))
    expect("coincident sun keeps default direction", w, numsuns=1, dx=0, dy=0, dz=-1)
    w, _ = run_parse(exe, WORLD + target + ent(*sun, ("mangle", "90 0 0")))
    expect("coincident sun uses explicit angles", w, numsuns=1, dx=0, dy=1, dz=0)
    w, L = run_parse(exe, WORLD + ent(("classname", "light"), ("sun", "1"), ("light", "150")))
    expect("sun without the underscore is nothing", w, n=1, numsuns=0, flags=0)

    # worldspawn summary, and surface templates
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("light", "20"), ("_sunlight", "250"),
                              ("_sun_mangle", "0 -60 0"), ("_sunlight_color", "255 0 0"),
                              ("_minlight_color", "0 0.5 1"))
                     + ent(("classname", "light"), ("_surface", "*lava1"))
                     + ent(("classname", "light")))
    expect("worldspawn", w, n=1, minlight=20, flags=RTW_SUN | RTW_MINLIGHT | RTW_EXTRAS | RTW_MODERN,
           sunlight=250, sr=1, sg=0, sb=0, mr=0, mg=0.5, mb=1,
           dx=math.cos(math.radians(-60)), dy=0, dz=math.sin(math.radians(-60)))
    w, L = run_parse(exe, WORLD + ent(("classname", "light")))
    expect("worldspawn defaults", w, flags=0, minlight=0, sunlight=0, dx=0, dy=0, dz=-1,
           sr=1, sg=1, sb=1, mr=1, mg=1, mb=1)
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_bounce", "0")) + ent(("classname", "light")))
    expect("_bounce 0 is no extra", w, flags=RTW_MODERN)
    w, L = run_parse(exe, ent(("classname", "worldspawn"), ("_sunlight2", "100")))
    expect("_sunlight2 is an extra", w, flags=RTW_EXTRAS | RTW_MODERN)

    # the tokenizer: comments, quotes holding spaces and braces
    w, L = run_parse(exe, '// a comment\n{ "classname" "worldspawn" "message" "a } b {" }\n'
                     '/* { "classname" "light" } */\n'
                     '{ "classname" "light" // trailing\n "origin" "5 6 7" }\n'
                     '{ classname light light 123 }')
    if len(L) != 2:
        raise Fail("tokenizer: %d lights, want 2" % len(L))
    expect("tokenizer origin", L[0], ox=5, oy=6, oz=7, entnum=1)
    expect("bare words", L[1], light=123, entnum=2)

    # the cap
    w, L = run_parse(exe, WORLD + ent(("classname", "light")) * 3, maxl=2)
    expect("cap", w, n=2, overflow=1)
    if len(L) != 2:
        raise Fail("cap: %d lights" % len(L))

    signature = "\xef\xbb\xbf"
    lump = WORLD + ent(("classname", "light"), ("light", "123"))
    w, lights = run_parse(exe, signature + lump)
    expect("UTF-8 entity lump", w, numentities=2, n=1)
    expect("light after signature", lights[0], light=123, entnum=1)
    w, _ = run_parse(exe, signature)
    expect("signature without entities", w, numentities=0, n=0)

    for newline in ("\r", "\r\n", "\n"):
        lump = WORLD + '// {"classname" "light"}\n' + ent(("classname", "light"), ("light", "123"))
        w, lights = run_parse(exe, lump.replace("\n", newline))
        expect("line comment before light", w, numentities=2, n=1)
        expect("light after %r" % newline, lights[0], light=123)

    full = WORLD + "{ }\n" * 8191 + "// end of table\n"
    w, _ = run_parse(exe, full)
    expect("full table with trailing comment", w, numentities=8192, flags=0)
    w, _ = run_parse(exe, full + ent(("classname", "light")))
    expect("entity truncation is distinct from light overflow", w, numentities=8192,
           flags=RTW_TRUNCATED, n=0, overflow=0)

    # Only closed records may contribute lights or change the lump dialect.
    for cut in ('{ "classname" "light" "origin" "1 2', '{ "classname"', '{', '"', '',
                '{ "classname" "worldspawn" "_sunlight" "120" "_anglescale" "1"'):
        w, _ = run_parse(exe, cut)
        expect("incomplete world", w, n=0, numentities=0, flags=0, sunlight=0, dz=-1, sas=.5)
    w, L = run_parse(exe, WORLD + ent(("classname", "light"), ("delay", "2"))
                     + '{ "classname" "light" "_light" "500"')
    expect("discard partial trailing light", w, n=1, numentities=2, flags=0)
    expect("partial light cannot change earlier falloff", L[0], formula=0)


def check_contrib(exe):
    s20 = math.cos(math.radians(20))
    # origin light anglescale flags spot spotcos p n -> want; linear, atten 1,
    # reach |light|, unless a 4-tuple (formula, atten, radius) follows
    cases = [
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 200.0),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (100, 0, 0), (0, 0, 1),
         (300 - math.sqrt(2) * 100) * (0.5 + 0.5 * math.sqrt(0.5))),
        ((0, 0, 100), 300, 1.0, 0, (0, 0, 0), 0, (100, 0, 0), (0, 0, 1),
         (300 - math.sqrt(2) * 100) * math.sqrt(0.5)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, -1), 0.0),     # behind
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 100), (0, 0, 1), 0.0),    # on the plane
        ((0, 0, 300), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 0.0),      # at its reach
        ((0, 0, 400), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 0.0),      # past it
        ((0, 0, 400), -300, 0.5, DARK, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 0.0),  # a dark one past it
        ((0, 0, 100), 300, 0.5, SPOT, (0, 0, -1), s20, (100 * math.tan(math.radians(10)), 0, 0), (0, 0, 1),
         (300 - 100 / math.cos(math.radians(10))) * (0.5 + 0.5 * math.cos(math.radians(10)))),
        ((0, 0, 100), 300, 0.5, SPOT, (0, 0, -1), s20, (100 * math.tan(math.radians(30)), 0, 0), (0, 0, 1), 0.0),
        ((0, 0, 100), 300, 0.5, SPOT, (0, 0, 1), s20, (0, 0, 0), (0, 0, 1), 0.0),  # pointing away
        ((0, 0, 100), -300, 0.5, DARK, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), -200.0),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 100.0, (0, 2, 150)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 300 * 128 / 100.0, (1, 1, 19200)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 300 * 128 / 200.0, (1, 2, 9600)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 300 * 16384 / 200.0 ** 2, (2, 2, 784)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 300.0, (3, 1, 4096)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 300 * 16384 / 228.0 ** 2, (5, 1, 1440)),
        ((0, 0, 100), 300, 0.5, 0, (0, 0, 0), 0, (0, 0, 0), (0, 0, 1), 0.0, (1, 1, 99)),
    ]
    lines = []
    for c in cases:
        o, li, a, fl, sd, sc, p, n = c[:8]
        fa = c[9] if len(c) > 9 else (0, 1, abs(li))
        lines.append(" ".join(str(float(x)) for x in (*o, li, a)) + " %d %d " % (fl, fa[0]) +
                     " ".join(str(float(x)) for x in (fa[1], fa[2], *sd, sc, *p, *n)))
    r = subprocess.run([str(exe), "contrib"], input="\n".join(lines) + "\n",
                       capture_output=True, text=True, timeout=30)
    got = [float(x) for x in r.stdout.split()]
    if len(got) != len(cases):
        raise Fail("contrib: %d answers for %d cases" % (len(got), len(cases)))
    for i, (c, g) in enumerate(zip(cases, got)):
        if not close(g, c[8], 1e-3):
            raise Fail("contrib case %d: %.4f, want %.4f" % (i, g, c[8]))


# --------------------------------------------------------------- the oracle
def tokens(s):
    s = s.removeprefix("\xef\xbb\xbf")
    i, n = 0, len(s)
    while True:
        while i < n and ord(s[i]) <= 32:
            i += 1
        if i >= n:
            return
        if s.startswith("//", i):
            while i < n and s[i] not in "\r\n":
                i += 1
            continue
        if s.startswith("/*", i):
            j = s.find("*/", i + 2)
            i = n if j < 0 else j + 2
            continue
        if s[i] == '"':
            j = s.find('"', i + 1)
            j = n if j < 0 else j
            yield s[i + 1:j][:1023]
            i = j + 1
            continue
        j = i
        while j < n and ord(s[j]) > 32:
            j += 1
        yield s[i:j][:1023]
        i = j


def num(s):
    m = re.match(r"\s*([-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?)", s)
    return float(m.group(1)) if m else 0.0


def vec3(s):
    m = re.match(r"\s*(\S+)\s+(\S+)\s+(\S+)", s)
    if not m:
        return None
    try:
        return [float(m.group(i)) for i in (1, 2, 3)]
    except ValueError:
        return None


def oracle(text, lit, maxl=2048):
    toks = list(tokens(text))
    ents, i = [], 0
    while i < len(toks) and toks[i] == "{":
        i += 1
        kv = []
        while i < len(toks) and toks[i] != "}":
            if i + 1 >= len(toks):
                i += 1
                break
            kv.append((toks[i], toks[i + 1]))
            i += 2
        i += 1
        ents.append(kv)
    world = dict(minlight=0.0, sunlight=0.0, flags=0, sun=[0, 0, -1.0], sunc=[1.0] * 3, minc=[1.0] * 3)
    sun_as = None
    world_as = 0.5

    def cscale(c):
        return [x / 255 for x in c] if max(c) > 1 else c

    def mangle(m):
        y, p = math.radians(m[0]), math.radians(m[1])
        return [math.cos(y) * math.cos(p), math.sin(y) * math.cos(p), math.sin(p)]

    modern = any(k.startswith("_") for kv in ents for k, v in kv)
    E = []
    for idx, kv in enumerate(ents):
        e = dict(classname="", target="", targetname="", origin=[0.0] * 3, light=None, ulight=None,
                 plight=None, angle=0.0, mangle=None, color=None, anglescale=None, style=0,
                 surface=False, wait=0.0, delay=0, falloff=0.0, sun=False)
        for k, v in kv:
            if k == "classname":
                e["classname"] = v[:31]
            elif k == "target":
                e["target"] = v
            elif k == "targetname":
                e["targetname"] = v
            elif k == "origin":
                o = vec3(v)
                if o:
                    e["origin"] = o
            elif k == "style":
                st = int(num(v)) if re.match(r"\s*[-+]?\d", v) else 0
                e["style"] = st if 0 <= st <= 255 else 0
            elif k == "angle":
                e["angle"] = num(v)
            elif k == "mangle":
                e["mangle"] = vec3(v)
            elif k == "_color":
                c = vec3(v)
                if c:
                    e["color"] = c
            elif k in ("_anglescale", "_anglesense"):
                e["anglescale"] = num(v)
            elif k == "_surface":
                e["surface"] = v != ""
            elif k == "light":
                e["light"] = num(v)
            elif k == "_light":
                e["ulight"] = num(v)
            elif k.startswith("light"):
                if e["plight"] is None:
                    e["plight"] = num(v)
            elif k == "wait":
                e["wait"] = num(v)
            elif k == "delay":
                e["delay"] = int(num(v)) if re.match(r"\s*[-+]?\d", v) else 0
            elif k == "_falloff":
                e["falloff"] = num(v)
            elif k == "_sun":
                e["sun"] = num(v) != 0
            if idx == 0:
                if k == "_sunlight":
                    world["sunlight"] = num(v)
                elif k in ("_sun_mangle", "_sunlight_mangle") and vec3(v):
                    world["sun"] = mangle(vec3(v))
                elif k == "_sunlight_color" and vec3(v):
                    world["sunc"] = cscale(vec3(v))
                elif k == "_minlight":
                    world["minlight"] = num(v)
                elif k == "_minlight_color" and vec3(v):
                    world["minc"] = cscale(vec3(v))
                elif k in ("_anglescale", "_anglesense"):
                    world_as = num(v)
                elif k in ("_sunlight2", "_sunlight3", "_bounce") and num(v) != 0:
                    world["flags"] |= RTW_EXTRAS
        e["islight"] = e["classname"].startswith("light")
        E.append(e)
    switch = []
    for idx, e in enumerate(E):
        if idx == 0 and e["classname"] == "worldspawn" and e["light"] is not None and world["minlight"] == 0:
            world["minlight"] = e["light"]
        if e["islight"]:
            if e["light"] is None:
                e["light"] = e["ulight"] if e["ulight"] is not None else \
                    (e["plight"] if e["plight"] is not None and not modern else 0.0)
            if e["light"] == 0:
                e["light"] = 300.0
            if e["targetname"] and not e["style"]:
                if e["targetname"] not in switch and 32 + len(switch) <= 255:
                    switch.append(e["targetname"])
                if e["targetname"] in switch:
                    e["style"] = 32 + switch.index(e["targetname"])
                else:
                    world["flags"] |= RTW_STYLE_OVERFLOW
    if modern:
        world["flags"] |= RTW_MODERN
    world["numsuns"] = 0

    def find(name):
        for j, f in enumerate(E):
            if f["targetname"] == name:
                return j
        return None

    for e in E:
        if e["target"]:
            j = find(e["target"])
            if j is not None and E[j]["style"]:
                e["style"] = E[j]["style"]
    out, over = [], 0
    for idx, e in enumerate(E):
        if not e["islight"]:
            continue
        if e["surface"]:
            world["flags"] |= RTW_EXTRAS
            continue
        aim = None
        if e["target"]:
            j = find(e["target"])
            if j is not None:
                d = [E[j]["origin"][k] - e["origin"][k] for k in range(3)]
                ln = math.sqrt(sum(x * x for x in d))
                if ln > 0:
                    aim = [x / ln for x in d]
        if aim is None and e["mangle"]:
            aim = mangle(e["mangle"])
        if modern and e["sun"]:
            world["numsuns"] += 1
            if world["sunlight"] == 0:
                world["sunlight"] = e["light"]
                if aim is not None:
                    world["sun"] = aim
                if e["color"]:
                    world["sunc"] = cscale(e["color"])
                sun_as = e["anglescale"]
            continue
        if len(out) >= maxl:
            over += 1
            continue
        a = e["anglescale"] if e["anglescale"] is not None and e["anglescale"] >= 0 else world_as
        formula, atten = 0, 1.0
        if modern:
            if e["delay"] in (1, 2, 3, 5):
                formula = e["delay"]
            if e["wait"] > 0:
                atten = e["wait"]
            if formula == 0 and e["falloff"] > 0:
                atten = abs(e["light"]) / e["falloff"]
        la = abs(e["light"])
        reach = {1: 64 * la / atten, 2: math.sqrt(8192 * la) / atten,
                 5: max(0.0, (math.sqrt(8192 * la) - 128) / atten), 3: MAXR}.get(formula, la / atten)
        L = dict(entnum=idx, classname=e["classname"] or "-", origin=e["origin"], light=e["light"],
                 radius=min(MAXR, reach), style=e["style"], flags=DARK if e["light"] < 0 else 0,
                 color=[1.0] * 3, spot=[0.0] * 3, spotcos=0.0, anglescale=min(1.0, max(0.0, a)),
                 formula=formula, atten=atten)
        if e["color"]:
            L["color"] = cscale(e["color"])
            L["flags"] |= COLORED
        elif lit and (e["classname"].startswith("light_flame") or e["classname"].startswith("light_torch")
                      or e["classname"] in ("light_gem", "light_candle", "light_lantern")):
            L["color"] = [1.0, 128 / 255, 64 / 255]
            L["flags"] |= TORCH
        if aim is not None:
            L["spot"] = aim
            half = e["angle"] * 0.5 if e["angle"] else 20.0
            L["spotcos"] = math.cos(math.radians(half))
            L["flags"] |= SPOT
        out.append(L)
    a = sun_as if sun_as is not None and sun_as >= 0 else world_as
    world["sas"] = min(1.0, max(0.0, a))
    if world["sunlight"]:
        world["flags"] |= RTW_SUN
    if world["minlight"]:
        world["flags"] |= RTW_MINLIGHT
    return world, out, over


def compare(exe, text, lit, label):
    w, L = run_parse(exe, text, lit)
    ow, oL, over = oracle(text, lit)
    if len(L) != len(oL) or int(w["n"]) != len(oL) or int(w["overflow"]) != over:
        raise Fail("%s: C has %d lights, oracle %d" % (label, len(L), len(oL)))
    if int(w["numsuns"]) != ow["numsuns"]:
        raise Fail("%s: %d suns, oracle %d" % (label, w["numsuns"], ow["numsuns"]))
    if int(w["flags"]) != ow["flags"]:
        raise Fail("%s: world flags %d, oracle %d" % (label, w["flags"], ow["flags"]))
    for k, v in (("minlight", ow["minlight"]), ("sunlight", ow["sunlight"]),
                 ("dx", ow["sun"][0]), ("dy", ow["sun"][1]), ("dz", ow["sun"][2]),
                 ("sr", ow["sunc"][0]), ("mb", ow["minc"][2]), ("sas", ow["sas"])):
        if not close(w[k], v):
            raise Fail("%s: world %s %s, oracle %s" % (label, k, w[k], v))
    for c, o in zip(L, oL):
        want = dict(entnum=o["entnum"], classname=o["classname"], ox=o["origin"][0], oy=o["origin"][1],
                    oz=o["origin"][2], light=o["light"], radius=o["radius"], style=o["style"],
                    flags=o["flags"], r=o["color"][0], g=o["color"][1], b=o["color"][2],
                    sx=o["spot"][0], sy=o["spot"][1], sz=o["spot"][2], spotcos=o["spotcos"],
                    anglescale=o["anglescale"], formula=o["formula"], atten=o["atten"])
        try:
            expect("%s light %d" % (label, o["entnum"]), c, **want)
        except Fail as f:
            raise Fail(str(f) + "\n  lump: " + text[:600])


def random_lump(rng, legacy):
    names = ["a", "b", "c", "dd", "e e"]
    classes = ["light", "light", "light_torch_castle", "light_flame_small_yellow", "light_gem",
               "light_globe", "lightning", "info_null", "func_door", "trigger_once", "Light"]
    out = []
    wkeys = [("classname", "worldspawn"), ("wad", "x.wad")]
    for k, gen in (("light", lambda: str(rng.randint(0, 40))), ("_sunlight", lambda: str(rng.randint(0, 300))),
                   ("_sun_mangle", lambda: "%d %d 0" % (rng.randint(0, 359), rng.randint(-90, 0))),
                   ("_bounce", lambda: rng.choice(["0", "1"])), ("_anglescale", lambda: rng.choice(["0", "0.3", "1"])),
                   ("_minlight_color", lambda: "255 128 0")):
        if rng.random() < 0.3 and not (legacy and k.startswith("_")):
            wkeys.append((k, gen()))
    rng.shuffle(wkeys)
    out.append(ent(*wkeys))
    for _ in range(rng.randint(0, 40)):
        kv = [("classname", rng.choice(classes)),
              ("origin", "%d %d %d" % (rng.randint(-512, 512), rng.randint(-512, 512), rng.randint(-512, 512)))]
        pool = [("light", lambda: str(rng.choice([0, 150, 300, -200, 450]))),
                ("lightvalue1", lambda: str(rng.randint(0, 25))), ("lightvalue2", lambda: str(rng.randint(0, 25))),
                ("_light", lambda: str(rng.randint(50, 400))),
                ("style", lambda: str(rng.choice([0, 1, 5, 33, 300, -1]))),
                ("targetname", lambda: rng.choice(names)), ("target", lambda: rng.choice(names + ["zz"])),
                ("angle", lambda: str(rng.choice([0, 30, 60, 90, 315]))),
                ("mangle", lambda: "%d %d 0" % (rng.randint(0, 359), rng.randint(-90, 90))),
                ("_color", lambda: rng.choice(["255 128 64", "1 0.5 0.25", "0 0 0", "300 10 10"])),
                ("color", lambda: "255 0 0"), ("wait", lambda: rng.choice(["100", "0.5", "-2", "2"])),
                ("delay", lambda: str(rng.randint(-1, 6))), ("_falloff", lambda: rng.choice(["0", "200", "450"])),
                ("_sun", lambda: rng.choice(["0", "1"])),
                ("_anglescale", lambda: rng.choice(["0", "0.25", "2"])), ("_surface", lambda: "*lava1"),
                ("spawnflags", lambda: "1")]
        for k, gen in rng.sample(pool, rng.randint(0, 6)):
            if k == "_surface" and rng.random() < 0.7:
                continue
            if legacy and k.startswith("_"):
                continue
            kv.append((k, gen()))
        rng.shuffle(kv)
        out.append(ent(*kv))
    return "".join(out)


def retail_lumps():
    base = os.environ.get("HEXEN2_BASEDIR")
    if not base:
        return None
    lumps = {}
    for pak in sorted(Path(base, "data1").glob("pak*.pak")):
        with open(pak, "rb") as f:
            magic, ofs, ln = struct.unpack("<4sii", f.read(12))
            if magic != b"PACK":
                continue
            f.seek(ofs)
            dirs = [struct.unpack("<56sii", f.read(64)) for _ in range(ln // 64)]
            for name, fo, fl in dirs:
                name = name.split(b"\0")[0].decode("latin1")
                if name.startswith("maps/") and name.endswith(".bsp"):
                    f.seek(fo)
                    head = f.read(12)
                    eo, el = struct.unpack("<ii", head[4:12])
                    f.seek(fo + eo)
                    lumps[name] = f.read(el).split(b"\0")[0].decode("latin1")
    return lumps


def check_oracle(exe):
    rng = random.Random(158)
    for i in range(400):
        compare(exe, random_lump(rng, legacy=(i % 4) < 2), i & 1, "random lump %d" % i)
    lumps = retail_lumps()
    if lumps is None:
        return "retail: skipped (set HEXEN2_BASEDIR to a retail install)"
    if not lumps:
        raise Fail("retail: HEXEN2_BASEDIR has no maps in data1/pak*.pak")
    total = spots = 0
    for name, text in sorted(lumps.items()):
        compare(exe, text, 0, name)
        compare(exe, text, 1, name + " with a .lit")
        w, L = run_parse(exe, text)
        total += len(L)
        spots += sum(1 for l in L if int(l["flags"]) & SPOT)
    return "retail: %d maps, %d lights, %d spotlights agree" % (len(lumps), total, spots)


# --------------------------------------------------------------- engine pins
def check_pins(texts):
    glue, rmisc, cmake, model = (texts[k] for k in (GLUE, RMISC, CMAKE, MODEL_C))
    if '{"r_rtlights_show", "0", CVAR_NONE}' not in glue:
        raise Fail("r_rtlights_show must default to 0, so the vanilla look is unchanged")
    if not re.search(r"if \(leaf->contents == CONTENTS_SOLID\)\s*\{\s*rtl_insolid\+\+;\s*continue;", glue):
        raise Fail("gl_rtlights.c must drop a light whose origin is in solid")
    if "RTL_ParseEntities (cl.worldmodel->entities, cl.worldmodel->haslit," not in glue:
        raise Fail("R_RTLights_NewMap must parse the world's lump with its .lit flag")
    m = re.search(r"\n\tif \(gl_coloredlight\.integer\)\n\t\{.*?_load_internal:", model, re.S)
    if not m or "loadmodel->haslit = true;" not in m.group(0):
        raise Fail("Mod_LoadLighting must set haslit on the .lit path only")
    init = re.search(r"void R_Init \(void\)\n\{.*?\n\}", rmisc, re.S)
    newmap = re.search(r"void R_NewMap \(void\)\n\{.*?\n\}", rmisc, re.S)
    if not init or "R_RTLights_Init ();" not in init.group(0):
        raise Fail("R_Init must call R_RTLights_Init")
    if not newmap or "R_RTLights_NewMap ();" not in newmap.group(0):
        raise Fail("R_NewMap must call R_RTLights_NewMap")
    gl = re.search(r"set\(GL_RENDERER_SOURCES(.*?)\n\)", cmake, re.S)
    soft = re.search(r"set\(SOFT_RENDERER_SOURCES(.*?)\n\)", cmake, re.S)
    if not gl or "gl_rtlights.c" not in gl.group(1):
        raise Fail("gl_rtlights.c must be in GL_RENDERER_SOURCES")
    if not soft or "gl_rtlights.c" in soft.group(1):
        raise Fail("gl_rtlights.c must stay out of SOFT_RENDERER_SOURCES (WEBSOFT)")
    if "r_rtlights_parse.c" in gl.group(1) or "r_rtlights_parse.c" in soft.group(1):
        raise Fail("r_rtlights_parse.c must stay out of C renderer sources (ported to Rust rtlights_parse)")
    rust_nonsoft = re.search(
        r'if\(NOT \(EMSCRIPTEN AND WEB_RENDERER STREQUAL "software"\)\)(.*?)else\(\)(.*?)endif\(\)',
        cmake,
        re.S,
    )
    if not rust_nonsoft or "rtlights_parse" not in rust_nonsoft.group(1):
        raise Fail("rtlights_parse must be in non-WEBSOFT RUST_ENGINE_CLIENT_FEATURES")
    if "rtlights_parse" in rust_nonsoft.group(2):
        raise Fail("rtlights_parse must stay out of WEBSOFT RUST_ENGINE_CLIENT_FEATURES")


MUTANTS = [
    (PARSE_C, "the sun ignores its _sun light's _anglescale", "\t\t\t\tsun_anglescale = e->anglescale;\n", ""),
    (PARSE_C, "the sun's anglescale unclamped",
     "world->sun_anglescale = RTL_Clamp01 (sun_anglescale >= 0.0f ? sun_anglescale : world_anglescale);",
     "world->sun_anglescale = (sun_anglescale >= 0.0f ? sun_anglescale : world_anglescale);"),
    (PARSE_C, "default 300 dropped",
     "if (e->light == 0.0f)\n\t\t\te->light = RTL_DEFAULT_LIGHT;", "if (0)\n\t\t\te->light = RTL_DEFAULT_LIGHT;"),
    (PARSE_C, "an exact light key does not win", "\t\tif (!e->haslight)\n", "\t\tif (1)\n"),
    (PARSE_C, "the last light* key wins", "\t\t\tif (!e->hasplight)\n", "\t\t\tif (1)\n"),
    (PARSE_C, "_light ignored", "\t\t\tif (e->hasulight)\n", "\t\t\tif (0)\n"),
    (PARSE_C, "lightvalue read in a modern lump", "else if (e->hasplight && !modern)", "else if (e->hasplight)"),
    (PARSE_C, "the dialect never modern", "\t\tif (key[0] == '_')\n\t\t\t*modern = 1;", "\t\tif (0)\n\t\t\t*modern = 1;"),
    (PARSE_C, "every lump modern", "int		n = 0, i, j, nswitch = 0, modern = 0;", "int		n = 0, i, j, nswitch = 0, modern = 1;"),
    (PARSE_C, "wait ignored", "\t\t\tif (e->wait > 0.0f)\n\t\t\t\tl->atten = e->wait;", ""),
    (PARSE_C, "a non-positive wait taken", "\t\t\tif (e->wait > 0.0f)\n", "\t\t\tif (e->wait != 0.0f)\n"),
    (PARSE_C, "delay 4 taken", "e->delay == RTL_FORMULA_NONE || e->delay == RTL_FORMULA_INVERSE2B)",
     "e->delay == RTL_FORMULA_NONE || e->delay == RTL_FORMULA_INVERSE2B || e->delay == 4)"),
    (PARSE_C, "_falloff ignored", "l->formula == RTL_FORMULA_LINEAR && e->falloff > 0.0f", "0"),
    (PARSE_C, "1/x reach", "r = 64.0f * a / atten;", "r = 128.0f * a / atten;"),
    (PARSE_C, "1/x^2 reach", "r = sqrtf (8192.0f * a) / atten;", "r = sqrtf (16384.0f * a) / atten;"),
    (PARSE_C, "reach uncapped", "return r < RTL_MAX_RADIUS ? r : RTL_MAX_RADIUS;", "return r;"),
    (PARSE_C, "linear reach ignores wait", "\t\tr = a / atten;", "\t\tr = a;"),
    (PARSE_C, "_sun lights kept as point lights", "if (modern && e->sun)", "if (0)"),
    (PARSE_C, "_sun overrides worldspawn", "\t\t\tif (world->sunlight == 0.0f)\n\t\t\t{", "\t\t\tif (1)\n\t\t\t{"),
    (PARSE_C, "1/x contribution", "add = l->light * 128.0f / x;", "add = l->light * 128.0f / dist;"),
    (PARSE_C, "1/x^2 contribution", "add = l->light * 16384.0f / (x * x);", "add = l->light * 16384.0f / x;"),
    (PARSE_C, "ericw 5 contribution", "add = l->light * 16384.0f / ((x + 128.0f) * (x + 128.0f));",
     "add = l->light * 16384.0f / (x * x);"),
    (PARSE_C, "linear contribution ignores wait", "add = l->light - x;", "add = l->light - dist;"),
    (PARSE_C, "only classname light is a light",
     'e->islight = !strncmp (e->classname, "light", 5);', 'e->islight = !strcmp (e->classname, "light");'),
    (PARSE_C, "classname matched without case", 'e->islight = !strncmp (e->classname, "light", 5);',
     'e->islight = !strncmp (e->classname, "light", 5) || !strncmp (e->classname, "Light", 5);'),
    (PARSE_C, "switch styles from 33", "e->style = RTL_FIRST_SWITCH_STYLE + j;",
     "e->style = RTL_FIRST_SWITCH_STYLE + j + 1;"),
    (PARSE_C, "a styled light takes a switch style", "if (e->targetname.len && !e->style)",
     "if (e->targetname.len)"),
    (PARSE_C, "MatchTargets dropped", "if (j < n && rtl_ents[j].style)\n\t\t\t\te->style = rtl_ents[j].style;",
     ""),
    (PARSE_C, "MatchTargets copies a zero style", "if (j < n && rtl_ents[j].style)\n", "if (j < n)\n"),
    (PARSE_C, "spot angle read as the half-angle", "e->angle * 0.5f :", "e->angle :"),
    (PARSE_C, "spot default 40 as a half-angle", "e->angle * 0.5f : RTL_SPOT_DEFAULT_HALF;",
     "e->angle * 0.5f : 40.0f;"),
    (PARSE_C, "mangle ignored", "if (!aimed && e->hasmangle)", "if (0)"),
    (PARSE_C, "mangle beats a target", "if (!aimed && e->hasmangle)", "if (e->hasmangle)"),
    (PARSE_C, "spot points away from the target", "RTL_TargetDir (e->origin, rtl_ents[j].origin, dir);",
     "RTL_TargetDir (rtl_ents[j].origin, e->origin, dir);"),
    (PARSE_C, "_color scale judged on red alone", "if (c[0] > 1.0f || c[1] > 1.0f || c[2] > 1.0f)",
     "if (c[0] > 1.0f)"),
    (PARSE_C, "torches orange without a .lit", "else if (litcolors && RTL_TorchClass", "else if (RTL_TorchClass"),
    (PARSE_C, "color read as _color", 'else if (!strcmp (key, "_color"))',
     'else if (!strcmp (key, "_color") || !strcmp (key, "color"))'),
    (PARSE_C, "surface templates kept as lights", "if (e->surface)\n\t\t{", "if (0)\n\t\t{"),
    (PARSE_C, "dark radius negative", "float	a = fabsf (light), r;", "float	a = light, r;"),
    (PARSE_C, "dark flag lost", "\t\t\tl->flags |= RTL_DARK;", "\t\t\t;"),
    (PARSE_C, "style out of range kept", "\t\t\t\te->style = 0;\t/* light.exe", "\t\t\t\te->style = RTL_MAX_STYLE;\t/* light.exe"),
    (PARSE_C, "worldspawn light not minlight", "\t\t\t\tworld->minlight = e->light;", "\t\t\t\tworld->minlight = 0.0f;"),
    (PARSE_C, "non-light relays lose inherited styles", "if (j < n && rtl_ents[j].style)",
     "if (e->islight && j < n && rtl_ents[j].style)"),
    (PARSE_C, "sun default points up", "world->sun_dir[2] = -1.0f;", "world->sun_dir[2] = 1.0f;"),
    (PARSE_C, "sun dir loses pitch", "dir[2] = (float)sin (p);", "dir[2] = 0.0f;"),
    (PARSE_C, "overflow not counted", "\t\t\tworld->overflow++;", "\t\t\t;"),
    (PARSE_C, "_bounce 0 counted", "if (RTL_KeyNonzero (value))\n\t\t\t\tworld->flags |= RTW_EXTRAS;",
     "world->flags |= RTW_EXTRAS;"),
    (PARSE_C, "anglescale not clamped", "l->anglescale = RTL_Clamp01 (", "l->anglescale = ("),
    (PARSE_C, "world anglescale ignored", "e->anglescale : world_anglescale", "e->anglescale : RTL_SCALECOS"),
    (PARSE_C, "// comments not skipped", "if (c == '/' && data[1] == '/')", "if (0)"),
    (PARSE_C, "block comments not skipped", "if (c == '/' && data[1] == '*')", "if (0)"),
    (PARSE_C, "contribution without the angle term",
     "return add * ((1.0f - l->anglescale) + l->anglescale * cosang);", "return add;"),
    (PARSE_C, "contribution with plain cos",
     "return add * ((1.0f - l->anglescale) + l->anglescale * cosang);", "return add * cosang;"),
    (PARSE_C, "lights the back of a face", "<= 0.0f)\n\t\treturn 0.0f;\n\tdist", "< -1e30f)\n\t\treturn 0.0f;\n\tdist"),
    (PARSE_C, "spot test inverted", "if (c < l->spotcos)", "if (c > l->spotcos)"),
    (PARSE_C, "dark falls off the wrong way", "add = l->light + x;", "add = l->light - x;"),
    (PARSE_C, "reach ignored", "if (dist >= l->radius)\n\t\treturn 0.0f;", ""),
    (GLUE, "show defaults on", '{"r_rtlights_show", "0", CVAR_NONE}', '{"r_rtlights_show", "1", CVAR_NONE}'),
    (GLUE, "lights in solid kept", "if (leaf->contents == CONTENTS_SOLID)", "if (0)"),
    (GLUE, "wrong light origin root", "model->nodes + model->hulls[0].firstclipnode;", "model->nodes;"),
    (GLUE, "the engine's strict point test", "node = node->children[d > -RTL_ON_EPSILON ? 0 : 1];",
     "node = node->children[d > 0 ? 0 : 1];"),
    (GLUE, "the epsilon the wrong way", "node = node->children[d > -RTL_ON_EPSILON ? 0 : 1];",
     "node = node->children[d > RTL_ON_EPSILON ? 0 : 1];"),
    (GLUE, "the .lit flag not passed", "cl.worldmodel->entities, cl.worldmodel->haslit,",
     "cl.worldmodel->entities, false,"),
    (MODEL_C, "haslit never set", "\t\tloadmodel->haslit = true;\n", ""),
    (RMISC, "NewMap hook removed", "\tR_RTLights_NewMap ();\t/* GitHub #158 */\n", ""),
    (RMISC, "Init hook removed", "\tR_RTLights_Init ();\t/* GitHub #158, the map's realtime lights */\n", ""),
    (CMAKE, "glue in the WEBSOFT list", "    ${COMMONDIR}/r_sky.c\n",
     "    ${COMMONDIR}/gl_rtlights.c\n    ${COMMONDIR}/r_sky.c\n"),
]


SOLID_HARNESS = r"""
#include <stdio.h>
typedef int qboolean;
typedef struct { float normal[3]; float dist; } mplane_t;
typedef struct mnode_s { int contents; mplane_t *plane; struct mnode_s *children[2]; } mnode_t;
typedef mnode_t mleaf_t;
typedef struct { mnode_t *nodes; struct { int firstclipnode; } hulls[1]; } qmodel_t;
#define CONTENTS_EMPTY -1
#define CONTENTS_SOLID -2
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
@@CODE@@
int main (void)
{
	/* x = 16: a wall's face, solid behind it (x < 16), open in front */
	mplane_t pl = { {1, 0, 0}, 16 };
	mnode_t empty = { CONTENTS_EMPTY, 0, {0, 0} }, solid = { CONTENTS_SOLID, 0, {0, 0} };
	mnode_t nodes[2] = { { CONTENTS_SOLID, 0, {0, 0} }, { 0, &pl, { &empty, &solid } } };
	qmodel_t m = { nodes, {{1}} };
	float pts[5][3] = { {17, 0, 0}, {16, 0, 0}, {15.95f, 0, 0}, {15.85f, 0, 0}, {0, 0, 0} };
	int want[5] = { 0, 0, 0, 1, 1 }, i, bad = 0;
	for (i = 0; i < 5; i++)
		if (RTL_OriginLeaf (&m, pts[i]) != (want[i] ? &solid : &empty))
		{
			printf ("origin x=%.2f: solid %d, want %d\n", pts[i][0], !want[i], want[i]);
			bad = 1;
		}
	return bad;
}
"""


def check_solid(cc, glue, td):
    m = re.search(r"#define RTL_ON_EPSILON.*?\nstatic mleaf_t \*RTL_OriginLeaf.*?\n\}\n", glue, re.S)
    if not m:
        raise Fail("could not lift RTL_OriginLeaf from " + GLUE)
    d = Path(td)
    (d / "solid.c").write_text(SOLID_HARNESS.replace("@@CODE@@", m.group(0)))
    r = subprocess.run([cc, "-std=c99", "-w", "-o", str(d / "solid"), str(d / "solid.c")],
                       capture_output=True, text=True)
    if r.returncode:
        raise Fail("solid test does not build:\n" + r.stderr)
    r = subprocess.run([str(d / "solid")], capture_output=True, text=True)
    if r.returncode:
        raise Fail("in-solid test (light.exe's TestLine epsilon): " + r.stdout)


def run_all(cc, texts, td, want_oracle=True):
    check_pins(texts)
    check_solid(cc, texts[GLUE], td)
    exe = build(cc, texts[PARSE_C], td, werror=want_oracle)
    check_rules(exe)
    check_contrib(exe)
    return check_oracle(exe) if want_oracle else None


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    files = [PARSE_C, GLUE, RMISC, CMAKE, MODEL_C]
    texts = {f: read(f) for f in files}
    with tempfile.TemporaryDirectory() as td:
        try:
            note = run_all(cc, texts, td)
        except Fail as f:
            sys.exit("FAIL: realtime light extraction (#158):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if texts[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, texts[rel].count(old), rel))
            mutated = dict(texts)
            mutated[rel] = texts[rel].replace(old, new)
            try:
                run_all(cc, mutated, td, want_oracle=False)
                # the rules and pins missed it; the oracle is the last line
                exe = build(cc, mutated[PARSE_C], td, werror=False)
                check_oracle(exe)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS realtime lights extracted as light.exe lit the map (#158): rules, contribution, "
          "400 random lumps against the oracle; %s; %d mutants caught" % (note, len(MUTANTS)))


if __name__ == "__main__":
    main()
