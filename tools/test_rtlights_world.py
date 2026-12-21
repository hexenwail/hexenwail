#!/usr/bin/env python3
"""The realtime world term lights a pixel as light.exe lit its luxel (GitHub #158, slice 2).

r_rtworld replaces a lit surface's lightmap with the map's own lights,
evaluated per pixel in world_dlight.inc (docs/design/realtime-lighting.md,
sections 5 and 6).  Four pieces carry it, and each is run here, not read:

  term     RTLightTerm, the shader function, compiled as C++ against a
           four-line vec3 shim and compared with RTL_Contribution
           (r_rtlights_parse.c, the reference slice 1 checked against
           light.exe) on 3000 seeded cases: every formula, dark lights,
           distance scales, spots, angle scales, points behind the face and
           past the reach
  gather   R_LightCluster_GatherLights, lifted from gl_lightcluster.c with
           stubs: dynamic lights keep their slots and the map lights get the
           rest, map lights come first in the list (the shader folds their
           sum in before the first dynamic light, so a dark dynamic light
           subtracts from it), every field is packed where lightgrid.inc
           reads it, a dynamic light carries rt.w -1, and r_dynamic 0 /
           gl_flashblend drop the dynamic lights only
  select   R_RTLights_Select and RTL_MarkLeaves, lifted from gl_rtlights.c
           and run on a three-leaf tree: a light's leaves are the ones its
           sphere touches, a light is culled by style, PVS and frustum (with
           the boundary cases), r_novis keeps every PVS, ranking is
           radius / distance with index ties, and the cap drops and counts
  pins     the Light struct is one layout in lightgrid.inc,
           lightcluster_comp.glsl and gpulight_t; ClusteredDlight's fold;
           models skip map lights; the world stages' r_rtworld lines; the
           switch is on only with a live grid, and the minlight is converted
           with the dynamic-light scale; the cvars default off; each
           light's leaves are cut to its own PVS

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
HDR = "engine/h2shared/r_rtlights.h"
PARSE_C = "engine/h2shared/r_rtlights_parse.c"
GLUE = "engine/h2shared/gl_rtlights.c"
LC = "engine/h2shared/gl_lightcluster.c"
DLIGHT = "engine/shaders/world_dlight.inc"
ALIAS = "engine/shaders/alias_dlight.inc"
GRID = "engine/shaders/lightgrid.inc"
COMP = "engine/shaders/lightcluster_comp.glsl"
FRAG = "engine/shaders/sworld_frag.glsl"
OPAQUE = "engine/shaders/sworld_opaque_frag.glsl"
EXT = ".github/workflows/extended.yml"
FILES = [HDR, PARSE_C, GLUE, LC, DLIGHT, ALIAS, GRID, COMP, FRAG, OPAQUE, EXT]

SPOT, DARK = 1, 8


class Fail(Exception):
    pass


def read(rel):
    return (ROOT / rel).read_text(errors="replace")


def strip_comments(s):
    return re.sub(r"/\*.*?\*/", "", s, flags=re.S)


def c_function(text, head):
    """The body of the top-level C function whose definition starts `head`."""
    i = text.find(head)
    if i < 0:
        raise Fail("no %r" % head)
    j = text.find("\n}\n", i)
    return text[i:j + 3]


def glsl_function(text, name):
    m = re.search(r"\nfloat %s\(" % name, text)
    if not m:
        raise Fail("world_dlight.inc: no float %s(" % name)
    i = m.start() + 1
    o = text.index("{", i)
    depth = 0
    for k in range(o, len(text)):
        depth += text[k] == "{"
        depth -= text[k] == "}"
        if depth == 0:
            return text[i:k + 1]
    raise Fail("unbalanced " + name)


def compile_and_run(cc, cxx, td, sources, stdin=""):
    d = Path(td)
    objs = []
    for name, (lang, text) in sources.items():
        (d / name).write_text(text)
    (d / "r_rtlights.h").write_text(TEXTS[HDR])
    exe = d / "t"
    for name, (lang, text) in sources.items():
        comp = cxx if lang == "c++" else cc
        std = "-std=c++11" if lang == "c++" else "-std=gnu99"
        o = d / (name + ".o")
        r = subprocess.run([comp, std, "-O1", "-w", "-I", str(d), "-c", str(d / name), "-o", str(o)],
                           capture_output=True, text=True)
        if r.returncode:
            raise Fail("does not build: %s\n%s" % (name, r.stderr[-2000:]))
        objs.append(str(o))
    r = subprocess.run([cxx, "-o", str(exe)] + objs + ["-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not link:\n" + r.stderr[-2000:])
    r = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise Fail("harness exited %d:\n%s%s" % (r.returncode, r.stdout[-3000:], r.stderr[-1000:]))
    return r.stdout


# ---------------------------------------------------------------- term

SHIM = r"""
#include <math.h>
#define highp
struct vec3 { float x, y, z; vec3 () {} vec3 (float a, float b, float c) : x(a), y(b), z(c) {} };
struct vec4 { float x, y, z, w; vec4 () {} vec4 (float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
static inline vec3 operator- (vec3 a, vec3 b) { return vec3 (a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 operator- (vec3 a) { return vec3 (-a.x, -a.y, -a.z); }
static inline float dot (vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float length (vec3 a) { return sqrtf (dot (a, a)); }
"""

TERM_DRIVER = r"""
extern "C" float shader_term (const float dv[3], const float n[3], const float sd[3], float spotcos,
                              float radius, float anglescale, const float rt[4])
{
    return RTLightTerm (vec3 (dv[0], dv[1], dv[2]), vec3 (n[0], n[1], n[2]), vec3 (sd[0], sd[1], sd[2]),
                        spotcos, radius, anglescale, vec4 (rt[0], rt[1], rt[2], rt[3]));
}
"""

TERM_MAIN = r"""
#include <stdio.h>
#include <string.h>
#include "r_rtlights.h"
float shader_term (const float dv[3], const float n[3], const float sd[3], float spotcos,
                   float radius, float anglescale, const float rt[4]);
int main (void)
{
    rtlight_t l;
    float p[3], n[3];
    while (1)
    {
        memset (&l, 0, sizeof(l));
        if (scanf ("%f %f %f %f %f %f %f %f %f %f %f %f %d %d %f %f %f %f %f %f",
                   &l.origin[0], &l.origin[1], &l.origin[2], &l.light, &l.radius,
                   &l.spotdir[0], &l.spotdir[1], &l.spotdir[2], &l.spotcos, &l.anglescale,
                   &l.atten, &l.color[0], &l.formula, &l.flags,
                   &p[0], &p[1], &p[2], &n[0], &n[1], &n[2]) != 20)
            break;
        {
            float dv[3] = { l.origin[0] - p[0], l.origin[1] - p[1], l.origin[2] - p[2] };
            float rt[4] = { l.light, l.atten, (float)l.formula, 0.0f };
            float sc = (l.flags & RTL_SPOT) ? l.spotcos : -2.0f;
            printf ("%.9g %.9g\n", RTL_Contribution (&l, p, n),
                    shader_term (dv, n, l.spotdir, sc, l.radius, l.anglescale, rt));
        }
    }
    return 0;
}
"""


def unit(v):
    m = math.sqrt(sum(x * x for x in v))
    return [x / m for x in v]


def term_cases(rng, n=3000):
    lines = []
    for i in range(n):
        formula = rng.choice([0, 0, 1, 2, 3, 5])
        light = rng.choice([300, 200, 75, 600, -150, 1.5]) * rng.choice([1, 1, 1, -1])
        atten = rng.choice([1.0, 1.0, 0.5, 2.0])
        if formula == 0:
            radius = abs(light) / atten
        else:
            radius = rng.choice([4096.0, 800.0, 300.0])
        n_ = unit([rng.uniform(-1, 1) for _ in range(3)])
        p = [rng.uniform(-300, 300) for _ in range(3)]
        # mostly in front of the face, within reach; some behind, some past
        dirv = unit([rng.uniform(-1, 1) for _ in range(3)])
        if sum(a * b for a, b in zip(dirv, n_)) < 0 and rng.random() < 0.8:
            dirv = [-x for x in dirv]
        dist = rng.choice([rng.uniform(1, max(2.0, radius * 0.99)), rng.uniform(radius * 0.99, radius * 1.2),
                           rng.uniform(1, 64)])
        o = [p[k] + dirv[k] * dist for k in range(3)]
        flags = 0
        sd, sc = [0.0, 0.0, 1.0], 0.0
        if rng.random() < 0.35:
            flags |= SPOT
            towards = unit([p[k] - o[k] + rng.uniform(-60, 60) for k in range(3)])
            sd, sc = towards, math.cos(math.radians(rng.choice([20, 10, 45, 80])))
        if light < 0:
            flags |= DARK
        ang = rng.choice([0.5, 0.5, 0.0, 1.0, 0.3])
        lines.append(" ".join("%.6f" % x for x in (o + [light, radius] + sd + [sc, ang, atten, 1.0]))
                     + " %d %d " % (formula, flags) + " ".join("%.6f" % x for x in p + n_))
    # exact edges: on the plane, at the reach, on the cone
    lines.append("0 0 10 300 300 0 0 1 0 0.5 1 1 0 0 5 5 10 0 0 1")      # pd == 0 -> 0
    lines.append("0 0 300 300 300 0 0 1 0 0.5 1 1 0 0 0 0 0 0 0 1")      # dist == radius -> 0
    lines.append("0 0 100 300 300 0 0 -1 0.8 0.5 1 1 0 1 0 59 20 0 0 1")  # just inside a cos 0.8 cone
    lines.append("0 0 100 300 300 0 0 -1 0.8 0.5 1 1 0 1 0 61 20 0 0 1")  # just outside
    return "\n".join(lines) + "\n"


def check_term(cc, cxx, td):
    body = glsl_function(TEXTS[DLIGHT], "RTLightTerm")
    out = compile_and_run(cc, cxx, td, {
        "term.cpp": ("c++", SHIM + body + TERM_DRIVER),
        "parse.c": ("c", TEXTS[PARSE_C]),
        "main.c": ("c", TERM_MAIN),
    }, term_cases(random.Random(158)))
    rows = [tuple(map(float, l.split())) for l in out.split("\n") if l.strip()]
    if len(rows) != 3004:
        raise Fail("term: %d results for 3004 cases" % len(rows))
    bad, lit = [], 0
    for k, (c, g) in enumerate(rows):
        lit += c != 0.0
        if abs(c - g) > 1e-3 * max(1.0, abs(c)):
            bad.append("case %d: RTL_Contribution %g, RTLightTerm %g" % (k, c, g))
    if bad:
        raise Fail("term: the shader disagrees with RTL_Contribution:\n  " + "\n  ".join(bad[:8]))
    if lit < 1000:
        raise Fail("term: only %d of 3004 cases lit; the cases have gone blind" % lit)
    return lit


# ---------------------------------------------------------------- gather

GATHER_PRE = r"""
#include <stdio.h>
#include <string.h>
#include "r_rtlights.h"
#define MAX_DLIGHTS 128
#define COMPILE_TIME_ASSERT(name, x) typedef int name##_check[(x) ? 1 : -1]
typedef struct { float origin[3]; float radius; double die; float minlight; float color[3]; int dark; } dlight_t;
typedef struct { int integer; float value; } cvar_t;
dlight_t cl_dlights[MAX_DLIGHTS];
struct { double time; } cl;
cvar_t r_dynamic, gl_flashblend;
static const rtlight_t *offer[MAX_DLIGHTS];
static int noffer, asked;
static rtlight_t L[4];
const rtlight_t *R_RTLights_Get (int i) { return &L[i]; }
int R_RTLights_Select (const rtlight_t **out, int max)
{
    int i, n = noffer < max ? noffer : max;
    asked = max;
    for (i = 0; i < n; i++) out[i] = offer[i];
    return n;
}
"""

GATHER_MAIN = r"""
static void dump (const char *tag)
{
    int i;
    printf ("%s n=%d d=%d asked=%d\n", tag, lc_numlights, lc_numdlights, asked);
    for (i = 0; i < lc_numlights; i++)
    {
        const gpulight_t *g = &lc_lights[i];
        printf ("%d src=%d o=%g,%g,%g r=%g c=%g,%g,%g m=%g sd=%g,%g,%g sc=%g rt=%g,%g,%g,%g\n", i, lc_src[i],
                g->origin[0], g->origin[1], g->origin[2], g->radius, g->color[0], g->color[1], g->color[2],
                g->minlight, g->spotdir[0], g->spotdir[1], g->spotdir[2], g->spotcos,
                g->rt[0], g->rt[1], g->rt[2], g->rt[3]);
    }
}
int main (void)
{
    int i;
    cl.time = 10.0;
    for (i = 0; i < 4; i++)
    {
        L[i].origin[0] = 100.0f * (i + 1); L[i].origin[1] = 7; L[i].origin[2] = -3;
        L[i].light = 300 - 50 * i; L[i].radius = 290 - 50 * i;
        L[i].color[0] = 1; L[i].color[1] = 0.5f; L[i].color[2] = 0.25f;
        L[i].spotdir[0] = 0; L[i].spotdir[1] = 0; L[i].spotdir[2] = -1;
        L[i].spotcos = 0.9f; L[i].anglescale = 0.25f * i; L[i].atten = 1.0f + i;
        L[i].formula = i == 3 ? 5 : i; L[i].style = 10 * i; L[i].flags = i == 1 ? RTL_SPOT : 0;
        L[i].viewfade = 1;
        offer[i] = &L[i];
    }
    noffer = 4;
    /* slots 3 and 7 alive, 5 dead, 9 zero radius */
    cl_dlights[3].die = 11; cl_dlights[3].radius = 200; cl_dlights[3].origin[0] = 33;
    cl_dlights[3].color[0] = cl_dlights[3].color[1] = cl_dlights[3].color[2] = 1; cl_dlights[3].minlight = 4;
    cl_dlights[7].die = 12; cl_dlights[7].radius = 150; cl_dlights[7].dark = 1;
    cl_dlights[7].color[0] = 1; cl_dlights[7].color[1] = 0.5f; cl_dlights[7].color[2] = 0;
    cl_dlights[5].die = 9; cl_dlights[5].radius = 200;
    cl_dlights[9].die = 11; cl_dlights[9].radius = 0;
    /* Live, positive-radius black lights must not reserve slots or shift
       the source indices of the two contributing dynamic lights. */
    cl_dlights[1].die = 11; cl_dlights[1].radius = 500;
    cl_dlights[6].die = 11; cl_dlights[6].radius = 500; cl_dlights[6].dark = 1;
    r_dynamic.integer = 1;
    R_LightCluster_GatherLights ();
    dump ("A");
    r_dynamic.integer = 0;
    R_LightCluster_GatherLights ();
    dump ("B");
    r_dynamic.integer = 1; gl_flashblend.integer = 1;
    R_LightCluster_GatherLights ();
    dump ("C");
    gl_flashblend.integer = 0;
    for (i = 0; i < MAX_DLIGHTS; i++) {
        cl_dlights[i].die = 11; cl_dlights[i].radius = 10 + i;
        cl_dlights[i].color[i % 3] = 1;
    }
    R_LightCluster_GatherLights ();
    printf ("D n=%d d=%d asked=%d first=%d last=%d\n", lc_numlights, lc_numdlights, asked, lc_src[0], lc_src[127]);
    /* a map light's name is its index in the map's list, whatever order
     * the selection hands them over in (gl_shadow.c caches on it) */
    r_dynamic.integer = 0; offer[0] = &L[3]; offer[1] = &L[1]; noffer = 2;
    R_LightCluster_GatherLights ();
    printf ("E n=%d src=%d,%d\n", lc_numlights, lc_src[0], lc_src[1]);
    return 0;
}
"""


def check_gather(cc, cxx, td):
    lc = TEXTS[LC]
    m = re.search(r"typedef struct \{[^}]*\} gpulight_t;", lc)
    if not m:
        raise Fail("gl_lightcluster.c: no gpulight_t")
    gather = c_function(lc, "static void R_LightCluster_GatherLights (void)")
    pre = GATHER_PRE + m.group(0) + "\nCOMPILE_TIME_ASSERT(gpulight_size, sizeof(gpulight_t) == 64);\n" \
        "static gpulight_t lc_lights[MAX_DLIGHTS];\nstatic int lc_src[MAX_DLIGHTS];\n" \
        "static int lc_numlights, lc_numdlights;\n"
    out = compile_and_run(cc, cxx, td, {"gather.c": ("c", pre + gather + GATHER_MAIN)})
    want = """A n=6 d=2 asked=126
0 src=-2 o=100,7,-3 r=290 c=0.5,0.25,0.125 m=0 sd=0,0,-1 sc=-2 rt=300,1,0,0
1 src=-3 o=200,7,-3 r=240 c=0.5,0.25,0.125 m=0.25 sd=0,0,-1 sc=0.9 rt=250,2,1,10
2 src=-4 o=300,7,-3 r=190 c=0.5,0.25,0.125 m=0.5 sd=0,0,-1 sc=-2 rt=200,3,2,20
3 src=-5 o=400,7,-3 r=140 c=0.5,0.25,0.125 m=0.75 sd=0,0,-1 sc=-2 rt=150,4,5,30
4 src=3 o=33,0,0 r=200 c=1,1,1 m=4 sd=0,0,0 sc=0 rt=0,0,0,-1
5 src=7 o=0,0,0 r=150 c=-1,-0.5,-0 m=0 sd=0,0,0 sc=0 rt=0,0,0,-1
B n=4 d=0 asked=128
0 src=-2 o=100,7,-3 r=290 c=0.5,0.25,0.125 m=0 sd=0,0,-1 sc=-2 rt=300,1,0,0
1 src=-3 o=200,7,-3 r=240 c=0.5,0.25,0.125 m=0.25 sd=0,0,-1 sc=0.9 rt=250,2,1,10
2 src=-4 o=300,7,-3 r=190 c=0.5,0.25,0.125 m=0.5 sd=0,0,-1 sc=-2 rt=200,3,2,20
3 src=-5 o=400,7,-3 r=140 c=0.5,0.25,0.125 m=0.75 sd=0,0,-1 sc=-2 rt=150,4,5,30
C n=4 d=0 asked=128
0 src=-2 o=100,7,-3 r=290 c=0.5,0.25,0.125 m=0 sd=0,0,-1 sc=-2 rt=300,1,0,0
1 src=-3 o=200,7,-3 r=240 c=0.5,0.25,0.125 m=0.25 sd=0,0,-1 sc=0.9 rt=250,2,1,10
2 src=-4 o=300,7,-3 r=190 c=0.5,0.25,0.125 m=0.5 sd=0,0,-1 sc=-2 rt=200,3,2,20
3 src=-5 o=400,7,-3 r=140 c=0.5,0.25,0.125 m=0.75 sd=0,0,-1 sc=-2 rt=150,4,5,30
D n=128 d=128 asked=0 first=0 last=127
E n=2 src=-5,-3
"""
    if out != want:
        raise Fail("gather: got\n%s\nwant\n%s" % (out, want))


# ---------------------------------------------------------------- select

SELECT_PRE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include "r_rtlights.h"
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
#define CONTENTS_EMPTY -1
#define CONTENTS_SOLID -2
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define VectorSubtract(a,b,c) ((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])
#define VectorLength(v) sqrtf (DotProduct (v, v))
typedef struct { float normal[3]; float dist; } mplane_t;
typedef struct mnode_s { int contents; mplane_t *plane; struct mnode_s *children[2]; } mnode_t;
typedef mnode_t mleaf_t;
typedef struct { mnode_t *nodes; mleaf_t *leafs; int numleafs; struct { int firstclipnode; } hulls[1]; } qmodel_t;
typedef struct { int integer; float value; } cvar_t;
struct { qmodel_t *worldmodel; } cl;
cvar_t r_rtworld, r_fullbright, r_novis, r_rtworld_stats;
mplane_t frustum[4];
float r_origin[3];
mleaf_t *r_viewleaf;
int d_lightstylevalue[256];
static byte pvsbits[8];
static int pvscalls;
byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model) { (void)leaf; (void)model; pvscalls++; return pvsbits; }
#include <stdarg.h>
void Con_Printf (const char *fmt, ...)
{
    va_list args;
    va_start (args, fmt);
    vprintf (fmt, args);
    va_end (args);
}
static rtlight_t rtl_lights[RTL_MAX_LIGHTS];
static int rtl_numlights;
static const qmodel_t *rtl_model;
static byte *rtl_leafbits;
static int rtl_leafbytes;
static const mleaf_t *rtl_pvsleaf;
static int rtl_stat_off, rtl_stat_pvs, rtl_stat_frustum, rtl_stat_kept, rtl_stat_dropped;
static int rtl_stat_empty, rtl_stat_faded;
"""

SELECT_MAIN = r"""
static mplane_t planes[2];
static mnode_t nodes[2];
static mleaf_t leafs[4];
static qmodel_t world;
static byte bits[16];
static void marks (float x, float r)
{
    float o[3] = { x, 5, 5 };
    byte b[1] = { 0 };
    RTL_MarkLeaves (&world, world.nodes, o, r, b);
    printf ("mark %g %g -> %d\n", x, r, b[0]);
}
static void sel (const char *tag, int max)
{
    const rtlight_t *out[8];
    int i, n = R_RTLights_Select (out, max);
    printf ("%s n=%d off=%d pvs=%d fr=%d kept=%d drop=%d :", tag, n, rtl_stat_off, rtl_stat_pvs,
            rtl_stat_frustum, rtl_stat_kept, rtl_stat_dropped);
    for (i = 0; i < n; i++) printf (" %d", (int)(out[i] - rtl_lights));
    printf ("\n");
    if (rtl_stat_empty || rtl_stat_faded)
        printf ("no output %d faded %d\n", rtl_stat_empty, rtl_stat_faded);
}
int main (void)
{
    int i;
    /* Unaligned PVS rows, including partial words and a matching
       sentinel just past each row that must not make it visible. */
    for (int n = 0; n <= 65; n++)
    {
        byte a[67] = {0}, b[69] = {0};
        a[n+1] = b[n+3] = 1;
        if (RTL_LeafSetsOverlap (a+1, b+3, n)) return 1;
        for (i = 0; i < n; i++)
        {
            a[i+1] = b[i+3] = 128;
            if (!RTL_LeafSetsOverlap (a+1, b+3, n)) return 1;
            a[i+1] = b[i+3] = 0;
        }
    }
    /* node 0: x = 0, front leaf 1; back node 1: x = -100, front leaf 2, back leaf 3 (solid) */
    planes[0].normal[0] = 1; planes[0].dist = 0;
    planes[1].normal[0] = 1; planes[1].dist = -100;
    nodes[0].contents = 0; nodes[0].plane = &planes[0];
    nodes[0].children[0] = &leafs[1]; nodes[0].children[1] = &nodes[1];
    nodes[1].contents = 0; nodes[1].plane = &planes[1];
    nodes[1].children[0] = &leafs[2]; nodes[1].children[1] = &leafs[3];
    leafs[0].contents = CONTENTS_SOLID; leafs[1].contents = CONTENTS_EMPTY;
    leafs[2].contents = CONTENTS_EMPTY; leafs[3].contents = CONTENTS_SOLID;
    world.nodes = nodes; world.leafs = leafs; world.numleafs = 3;
    marks (50, 40); marks (50, 50); marks (50, 60); marks (-50, 40); marks (-50, 60); marks (-150, 60);

    /* five lights, all leaf 1 or 2; the frustum is x > -1000 and three planes far out */
    cl.worldmodel = &world; rtl_model = &world; r_rtworld.integer = 1; r_viewleaf = &leafs[1];
    for (i = 0; i < 4; i++) { frustum[i].normal[i & 1 ? 1 : 0] = i < 2 ? 1 : -1; frustum[i].dist = -1000; }
    for (i = 0; i < 256; i++) d_lightstylevalue[i] = 264;
    rtl_numlights = 5; rtl_leafbytes = 1; rtl_leafbits = bits;
    /* The light straddles both empty leaves, but its centre is in leaf 2,
       which sees only itself. The corona and the shaded sphere must agree. */
    rtl_lights[0].origin[0] = -50;
    rtl_lights[0].radius = 60;
    pvsbits[0] = 2;
    rtl_lights[0].leaf = 1;
    RTL_LightLeaves (&rtl_lights[0], bits);
    printf ("centre %d lit %d\n", rtl_lights[0].leaf, bits[0]);
    world.hulls[0].firstclipnode = 1;
    rtl_lights[0].origin[0] = 50;
    rtl_lights[0].radius = 10;
    bits[0] = 0;
    RTL_LightLeaves (&rtl_lights[0], bits);
    printf ("subtree lit %d\n", bits[0]);
    world.hulls[0].firstclipnode = 0;
    for (i = 0; i < 5; i++)
    {
        rtl_lights[i].origin[0] = 10.0f * i; rtl_lights[i].origin[1] = 0; rtl_lights[i].origin[2] = 0;
        rtl_lights[i].radius = 100; rtl_lights[i].style = i;
        rtl_lights[i].color[0] = 1;
        bits[i] = i == 3 ? 2 : 1;
    }
    r_origin[0] = 0;
    pvsbits[0] = 3;
    sel ("all", 8);                       /* ranked by radius / distance, nearest first */
    sel ("cap", 2);
    /* 4141/4142 beats 4140/4141 for the last slot, but both round to
       the same float. Only an actual tie should favour the lower index. */
    rtl_lights[3].radius = 4140; rtl_lights[3].origin[0] = 4141;
    rtl_lights[4].radius = 4141; rtl_lights[4].origin[0] = 4142;
    sel ("precision", 4);
    rtl_lights[3].radius = rtl_lights[4].radius = 100;
    /* At 32 units a 1/256-unit lateral offset disappears in float distance. */
    rtl_lights[3].origin[0] = rtl_lights[4].origin[0] = 32;
    rtl_lights[3].origin[1] = 1.0f / 256;
    sel ("lateral", 4);
    /* The distance rounds to 32 in float, inside a one-ULP fade interval. */
    rtl_lights[3].origin[0] = rtl_lights[3].fademin = nextafterf (32, 0);
    rtl_lights[3].origin[1] = .01f;
    rtl_lights[3].fademax = 32;
    sel ("fadeedge", 8);
    /* A small camera translation disappears if subtraction happens in float. */
    rtl_lights[3].origin[0] = 32;
    rtl_lights[3].origin[1] = 0;
    r_origin[0] = 0x1p-21f;
    sel ("translated", 8);
    r_origin[0] = 0;
    rtl_lights[3].fademin = rtl_lights[3].fademax = 0;
    rtl_lights[3].origin[0] = 30; rtl_lights[4].origin[0] = 40;
    /* The two nearest sources contribute nothing. Keep a blue-only
       light and a subtractive green light even at a two-light cap. */
    rtl_lights[0].color[0] = 0;
    rtl_lights[1].radius = 0;
    rtl_lights[2].color[0] = 0; rtl_lights[2].color[2] = 1;
    rtl_lights[3].color[0] = 0; rtl_lights[3].color[1] = -1;
    sel ("output", 2);
    rtl_lights[0].color[0] = 1;
    rtl_lights[1].radius = 100;
    rtl_lights[1].fademin = 10; rtl_lights[1].fademax = 30;
    rtl_lights[2].fademin = 10; rtl_lights[2].fademax = 30;
    rtl_lights[3].fademin = 10; rtl_lights[3].fademax = 30;
    sel ("fade", 8);
    printf ("brightness %g %g %g\n", rtl_lights[1].viewfade, rtl_lights[2].viewfade, rtl_lights[3].viewfade);
    /* Light 2 has twice the apparent radius of 4 but only 1/6 brightness. */
    rtl_lights[2].fademax = 22;
    sel ("fadecap", 3);
    r_rtworld_stats.integer = 1;
    sel ("saturated", 0);
    r_rtworld_stats.integer = 0;
    for (i = 1; i <= 3; i++) rtl_lights[i].fademax = 0;
    rtl_lights[4].radius = 1000;          /* farthest, but reaches far: ranks first */
    sel ("reach", 2);
    rtl_lights[4].radius = 100;
    rtl_lights[0].origin[0] = 0.6f;       /* under 1 unit both count as 1: a tie, which index breaks */
    rtl_lights[1].origin[0] = 0.2f;
    sel ("near", 2);
    rtl_lights[0].origin[0] = 0;
    rtl_lights[1].origin[0] = 10;
    d_lightstylevalue[2] = 0;
    sel ("styleoff", 8);
    d_lightstylevalue[2] = 264;
    r_viewleaf = &leafs[2];
    d_lightstylevalue[3] = 0;
    /* Change leaves while light 3 is switched off. Its old visibility
       must not survive when the style turns back on in the same leaf. */
    pvsbits[0] = 1;
    sel ("offleaf", 8);
    d_lightstylevalue[3] = 264;
    sel ("pvs", 8);
    r_novis.integer = 1;
    sel ("novis", 8);
    r_novis.integer = 0;
    r_viewleaf = &leafs[1];
    pvsbits[0] = 3;
    sel ("pvs2", 8);
    rtl_lights[1].origin[0] = -1100;      /* exactly radius behind the plane: culled */
    sel ("frustum", 8);
    rtl_lights[1].origin[0] = -1099.9f;   /* just inside */
    sel ("frustum2", 8);
    rtl_lights[1].origin[0] = 10;
    r_rtworld.integer = 0;
    sel ("off", 8);
    r_rtworld.integer = 1; r_fullbright.integer = 1;
    sel ("fullbright", 8);
    r_fullbright.integer = 0; rtl_model = NULL;
    sel ("nomap", 8);
    rtl_model = &world;
    sel ("zero", 0);
    /* Late winners, ties across the cutoff, and no reordering at capacity. */
    r_novis.integer = 1;
    for (i = 0; i < 5; i++)
    {
        rtl_lights[i] = rtl_lights[0];
        rtl_lights[i].radius = 100 + i / 2;
    }
    sel ("last", 1);
    sel ("tied", 2);
    sel ("fits", 5);
    return 0;
}
"""

SELECT_WANT = """mark 50 40 -> 1
mark 50 50 -> 1
mark 50 60 -> 3
mark -50 40 -> 2
mark -50 60 -> 3
mark -150 60 -> 2
centre 1 lit 2
subtree lit 2
all n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
cap n=2 off=0 pvs=0 fr=0 kept=2 drop=3 : 0 1
precision n=4 off=0 pvs=0 fr=0 kept=4 drop=1 : 0 1 2 4
lateral n=4 off=0 pvs=0 fr=0 kept=4 drop=1 : 0 1 2 4
fadeedge n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
translated n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
output n=2 off=0 pvs=0 fr=0 kept=2 drop=1 : 2 3
no output 2 faded 0
fade n=4 off=0 pvs=0 fr=0 kept=4 drop=0 : 0 1 2 4
no output 0 faded 1
brightness 1 0.5 0
fadecap n=3 off=0 pvs=0 fr=0 kept=3 drop=1 : 0 1 4
no output 0 faded 1
rtworld: 5 lights, 0 active, 4 dropped past the cap; culled 0 style off, 0 PVS, 0 frustum, 0 no output, 1 faded
saturated n=0 off=0 pvs=0 fr=0 kept=0 drop=4 :
no output 0 faded 1
reach n=2 off=0 pvs=0 fr=0 kept=2 drop=3 : 0 4
near n=2 off=0 pvs=0 fr=0 kept=2 drop=3 : 0 1
styleoff n=4 off=1 pvs=0 fr=0 kept=4 drop=0 : 0 1 3 4
offleaf n=4 off=1 pvs=0 fr=0 kept=4 drop=0 : 0 1 2 4
pvs n=4 off=0 pvs=1 fr=0 kept=4 drop=0 : 0 1 2 4
novis n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
pvs2 n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
frustum n=4 off=0 pvs=0 fr=1 kept=4 drop=0 : 0 2 3 4
frustum2 n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
off n=0 off=0 pvs=0 fr=0 kept=0 drop=0 :
fullbright n=0 off=0 pvs=0 fr=0 kept=0 drop=0 :
nomap n=0 off=0 pvs=0 fr=0 kept=0 drop=0 :
zero n=0 off=0 pvs=0 fr=0 kept=0 drop=0 :
last n=1 off=0 pvs=0 fr=0 kept=1 drop=4 : 4
tied n=2 off=0 pvs=0 fr=0 kept=2 drop=3 : 4 2
fits n=5 off=0 pvs=0 fr=0 kept=5 drop=0 : 0 1 2 3 4
"""


def check_select(cc, cxx, td):
    g = TEXTS[GLUE]
    parts = [c_function(g, "static void RTL_MarkLeaves ("),
             c_function(g, "static void RTL_LightLeaves ("),
             c_function(g, "int R_RTLights_Shading (void)"),
             re.search(r"typedef struct \{[^{}]*\} rtlrank_t;", g).group(0) + "\n",
             c_function(g, "static qboolean RTL_Better ("),
             c_function(g, "static void RTL_Sift ("),
             c_function(g, "static qboolean RTL_LeafSetsOverlap ("),
             c_function(g, "int R_RTLights_Select (")]
    out = compile_and_run(cc, cxx, td, {"select.c": ("c", SELECT_PRE + "\n".join(parts) + SELECT_MAIN)})
    if out != SELECT_WANT:
        raise Fail("select: got\n%s\nwant\n%s" % (out, SELECT_WANT))


# ---------------------------------------------------------------- pins

def struct_fields(text):
    return re.findall(r"\b(vec3|float|vec4)\s+(\w+)\s*;", text)


def check_pins():
    errors = []
    grid = strip_comments(TEXTS[GRID])
    m = re.search(r"struct Light \{(.*?)\};", grid, re.S)
    comp = strip_comments(TEXTS[COMP])
    m2 = re.search(r"struct Light\s*\{(.*?)\};", comp, re.S)
    lc = strip_comments(TEXTS[LC])
    m3 = re.search(r"typedef struct \{(.*?)\} gpulight_t;", lc, re.S)
    want = [("vec3", "origin"), ("float", "radius"), ("vec3", "color"), ("float", "minlight"),
            ("vec3", "spotdir"), ("float", "spotcos"), ("vec4", "rt")]
    if not m or struct_fields(m.group(1)) != want:
        errors.append("lightgrid.inc: Light must be %s" % want)
    if not m2 or struct_fields(m2.group(1)) != want:
        errors.append("lightcluster_comp.glsl: Light must be lightgrid.inc's")
    cfields = re.findall(r"float\s+(\w+)(\[(\d)\])?;", m3.group(1)) if m3 else []
    if [(n, k or "1") for n, _, k in cfields] != [("origin", "3"), ("radius", "1"), ("color", "3"),
                                                  ("minlight", "1"), ("spotdir", "3"), ("spotcos", "1"),
                                                  ("rt", "4")]:
        errors.append("gl_lightcluster.c: gpulight_t must mirror Light field for field")
    if "COMPILE_TIME_ASSERT(gpulight_size, sizeof(gpulight_t) == 64);" not in lc:
        errors.append("gpulight_t must be pinned at 64 bytes")

    dl = strip_comments(TEXTS[DLIGHT])
    cd = dl[dl.index("vec3 RtFold("):]
    for rx, why in (
        (r"bool folded = u_rtworld\.x < 0\.5;\s*vec3 rtsum = vec3\(0\.0\);", "the fold starts done unless r_rtworld"),
        (r"vec3 lpos = \(u_lightview \* vec4\(Lights\[i\]\.origin, 1\.0\)\)\.xyz;\s*"
         r"if \(Lights\[i\]\.rt\.w >= 0\.0\) \{\s*float t = RTLightTerm\(lpos - p, N, mat3\(u_lightview\) \* "
         r"Lights\[i\]\.spotdir,\s*Lights\[i\]\.spotcos, Lights\[i\]\.radius,\s*Lights\[i\]\.minlight, "
         r"Lights\[i\]\.rt\);\s*(?:if \(shadowed && t != 0\.0\) t \*= DlShadowFactor\(i, wp, nw\);\s*)?vec3 c = t \* LightStyles\[int\(Lights\[i\]\.rt\.w\)\] \* Lights\[i\]\.color;\s*"
         r"if \(m\.on && t > 0\.0\) \{[^{}]*\}\s*rtsum \+= c;\s*"
         r"continue;\s*\}\s*if \(!folded\) \{\s*lm = RtFold\(lm, rtsum, rtspec, m, spec\);\s*"
         r"folded = true;\s*\}\s*float pdist",
         "a map light adds its styled term to rtsum, and the sum is folded in before the first dynamic light"),
        (r"if \(!folded\) lm = RtFold\(lm, rtsum, rtspec, m, spec\);\s*"
         r"float peak = max\(1\.0, max\(lm\.r, max\(lm\.g, lm\.b\)\)\);\s*spec /= peak;\s*return lm / peak;",
         "a frame of map lights only folds at the end, before the ceiling (#1310)"),
        (r"if \(!m\.on\) return max\(lm \+ rtsum \* u_dlight_scale, u_rtmin\);",
         "with no material the fold is slice 2's: the sum scaled, with the minlight floor"),
    ):
        if not re.search(rx, cd):
            errors.append("world_dlight.inc ClusteredDlight: " + why)
    if not re.search(r"vec3 ClusteredDlight\(vec3 lm, highp vec3 p\) \{\s*RtMaterial m;\s*m\.on = false;", dl):
        errors.append("world_dlight.inc: ClusteredDlight must be ClusteredDlightMat with no material")
    al = strip_comments(TEXTS[ALIAS])
    if not re.search(r"bits &= bits - 1u;\s*if \(Lights\[i\]\.rt\.w >= 0\.0\) continue;", al):
        errors.append("alias_dlight.inc: a model must skip the map lights")
    for f in (FRAG, OPAQUE):
        t = strip_comments(TEXTS[f])
        if not re.search(r"if \(u_rtworld\.x > 0\.5\) lm\.rgb \*= u_rtworld\.y;\s*"
                         r"bool rtORM = [^;]*;\s*bool rtmat = [^;]*;\s*vec3 rtspec = vec3\(0\.0\);\s*"
                         r"if \(rtmat\) lm\.rgb = ClusteredDlightMat\([^;]*;\s*"
                         r"else if \(u_dlight_scale > 0\.0\) lm\.rgb = ClusteredDlight\(lm\.rgb, v_eyepos\);\s*"
                         r"else if \(u_rtworld\.x > 0\.5\) lm\.rgb = max\(lm\.rgb, u_rtmin\);", t):
            errors.append("%s: r_rtworld must scale the lightmap, then shade or floor it" % f)

    bfw = c_function(lc, "void R_LightCluster_BindForWorld (void)")
    if not re.search(r"float\s+on = \(lc_valid_this_frame && R_RTLights_Shading \(\)\) \? 1\.0f : 0\.0f;", bfw):
        errors.append("BindForWorld: r_rtworld is on only with a live grid")
    if not re.search(r"float\s+tolm = 256\.0f / \(255\.0f \* \(float\)\(1 << \(7 \+ \(gl_overbright\.integer \? 1 : 0\)\)\)\);"
                     r".*minlight\[c\] \*= tolm;.*R_SetWorldRTWorld \(on, R_RTLights_LightmapScale \(\), minlight\);", bfw, re.S):
        errors.append("BindForWorld: the minlight takes the dynamic-light scale")
    if "scale = 256.0f / (255.0f * (float)(1 << lmshift));" not in bfw:
        errors.append("BindForWorld: the dynamic-light scale changed; tolm must follow it")
    if not re.search(r"return R_LightCluster_ShadesAlias \(\) && lc_valid_this_frame &&\s*lc_numdlights > 0", lc):
        errors.append("R_LightCluster_AliasActive: models look up the grid only for dynamic lights")

    g = strip_comments(TEXTS[GLUE])
    for name, val in (("r_rtworld", "0"), ("r_rtworld_lightmaps", "0"), ("r_rtworld_stats", "0")):
        if not re.search(r'cvar_t\s+%s\s*=\s*\{"%s",\s*"%s"' % (name, name, val), g):
            errors.append("%s must default to %s" % (name, val))
    nm = c_function(g, "static void RTL_LoadLights (rtl_source_t source)")
    if not re.search(r"if \(cl\.worldmodel->haslit\)\s*\{\s*for \(i = 0; i < rtl_numlights; i\+\+\)\s*\{\s*"
                     r"rtlight_t\s*\*l = &rtl_lights\[i\];\s*float\s+m;\s*"
                     r"if \(l->flags & \(RTL_COLORED \| RTL_TORCHCOLOR \| RTL_DARK\)\)\s*continue;\s*"
                     r"R_LightPointColor \(l->origin, NULL\);\s*"
                     r"m = q_max \(lightcolor\[0\], q_max \(lightcolor\[1\], lightcolor\[2\]\)\);\s*"
                     r"if \(m <= 0\.0f\)\s*continue;\s*l->color\[0\] = lightcolor\[0\] / m;\s*"
                     r"l->color\[1\] = lightcolor\[1\] / m;\s*l->color\[2\] = lightcolor\[2\] / m;\s*"
                     r"l->flags \|= RTL_LITTINT;", nm):
        errors.append("R_RTLights_NewMap: on a .lit map, plain lights take the .lit's hue under them")
    lm = c_function(g, "void R_RTLights_MinLight (float out[3])")
    if not re.search(r"m = rtl_world\.minlight \* RTL_RANGESCALE \* \(float\)d_lightstylevalue\[0\] \* \(1\.0f / 256\.0f\);", lm):
        errors.append("R_RTLights_MinLight: minlight is in pre-rangescale units, at style 0")
    if "python3 tools/test_rtlights_world.py" not in TEXTS[EXT]:
        errors.append("extended.yml must run tools/test_rtlights_world.py")
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    # the shader term
    (DLIGHT, "term: behind test", "if (pd <= 0.0) return 0.0;", "if (pd < -1.0) return 0.0;"),
    (DLIGHT, "term: reach", "if (dist >= radius) return 0.0;", "if (dist > radius * 1.1) return 0.0;"),
    (DLIGHT, "term: spot sign", "if (-dot(spotdir, dv) < spotcos * dist) return 0.0;",
     "if (dot(spotdir, dv) < spotcos * dist) return 0.0;"),
    (DLIGHT, "term: atten", "float x = dist * rt.y;", "float x = dist;"),
    (DLIGHT, "term: linear", "add = (rt.x >= 0.0) ? rt.x - x : rt.x + x;", "add = rt.x - x;"),
    (DLIGHT, "term: 1/x", "add = rt.x * 128.0 / x;", "add = rt.x * 64.0 / x;"),
    (DLIGHT, "term: 1/x2", "add = rt.x * 16384.0 / (x * x);", "add = rt.x * 16384.0 / x;"),
    (DLIGHT, "term: none", "else if (rt.z < 3.5) add = rt.x;", "else if (rt.z < 3.5) add = rt.x * 0.5;"),
    (DLIGHT, "term: formula 5", "else add = rt.x * 16384.0 / ((x + 128.0) * (x + 128.0));",
     "else add = rt.x * 16384.0 / ((x + 64.0) * (x + 64.0));"),
    (DLIGHT, "term: angle", "return add * ((1.0 - anglescale) + anglescale * pd / dist);", "return add;"),
    # the fold
    (DLIGHT, "fold: not before dynamic lights", "            if (!folded) {\n                lm = RtFold(lm, rtsum, rtspec, m, spec);\n                folded = true;\n            }\n", ""),
    (DLIGHT, "fold: no style", "vec3 c = t * LightStyles[int(Lights[i].rt.w)] * Lights[i].color;",
     "vec3 c = t * Lights[i].color;"),
    (DLIGHT, "fold: no end fold", "    if (!folded) lm = RtFold(lm, rtsum, rtspec, m, spec);\n", ""),
    (DLIGHT, "fold: no floor without a material", "if (!m.on) return max(lm + rtsum * u_dlight_scale, u_rtmin);",
     "if (!m.on) return lm + rtsum * u_dlight_scale;"),
    (DLIGHT, "fold: the plain path shades a material", "    RtMaterial m;\n    m.on = false;", "    RtMaterial m;\n    m.on = true;"),
    (DLIGHT, "fold: always on", "bool folded = u_rtworld.x < 0.5;", "bool folded = false;"),
    (DLIGHT, "fold: map light shaded as a dlight", "            if (Lights[i].rt.w >= 0.0) {",
     "            if (Lights[i].rt.w > 1000.0) {"),
    (ALIAS, "models take map lights", "            if (Lights[i].rt.w >= 0.0) continue;\n", ""),
    (FRAG, "cutout stage: lightmap kept", "    if (u_rtworld.x > 0.5) lm.rgb *= u_rtworld.y;\n", ""),
    (OPAQUE, "opaque stage: no minlight floor", "    else if (u_rtworld.x > 0.5) lm.rgb = max(lm.rgb, u_rtmin);\n", ""),
    (GRID, "struct: rt before spotdir", "vec3 spotdir; float spotcos; vec4 rt; };", "vec4 rt; vec3 spotdir; float spotcos; };"),
    (COMP, "struct: compute pass stays 32 bytes", "    vec3  spotdir;\n    float spotcos;\n    vec4  rt;\n", ""),
    # the gather
    (LC, "gather: map lights take every slot", "nrt = R_RTLights_Select (rtl, MAX_DLIGHTS - n);",
     "nrt = R_RTLights_Select (rtl, MAX_DLIGHTS);"),
    (LC, "gather: colour without rangescale", "out->color[c] = l->color[c] * RTL_RANGESCALE * l->viewfade;",
     "out->color[c] = l->color[c] * l->viewfade;"),
    (LC, "gather: anglescale lost", "out->minlight = l->anglescale;", "out->minlight = 0.5f;"),
    (LC, "gather: every light a spot", "out->spotcos = (l->flags & RTL_SPOT) ? l->spotcos : -2.0f;",
     "out->spotcos = l->spotcos;"),
    (LC, "gather: style lost", "out->rt[3] = (float)l->style;", "out->rt[3] = 0.0f;"),
    (LC, "gather: formula lost", "out->rt[2] = (float)l->formula;", "out->rt[2] = 0.0f;"),
    (LC, "gather: dlight reads as map light", "		out->rt[3] = -1.0f;\n		out->origin[0] = dl->origin[0];",
     "		out->origin[0] = dl->origin[0];"),
    (LC, "gather: r_dynamic 0 drops map lights too", "	n = 0;\n	if (r_dynamic.integer && !gl_flashblend.integer)\n	{",
     "	n = 0;\n	if (!r_dynamic.integer || gl_flashblend.integer)\n		return;\n	{"),
    (LC, "gather: dlights not counted", "lc_numdlights = n;", "lc_numdlights = 0;"),
    (LC, "gather: black lights take slots", "if (!dl->color[0] && !dl->color[1] && !dl->color[2])",
     "if (0)"),
    (LC, "alias lookups for map lights", "	       lc_numdlights > 0 && !r_fullbright.integer;",
     "	       lc_numlights > 0 && !r_fullbright.integer;"),
    (LC, "bind: on without a grid", "float	on = (lc_valid_this_frame && R_RTLights_Shading ()) ? 1.0f : 0.0f;",
     "float	on = R_RTLights_Shading () ? 1.0f : 0.0f;"),
    (LC, "bind: minlight unscaled", "				minlight[c] *= tolm;\n", ""),
    # selection
    (GLUE, "select: style off kept", "if (d_lightstylevalue[l->style] <= 0)",
     "if (d_lightstylevalue[l->style] < 0)"),
    (GLUE, "select: empty lights take slots", "if (!RTL_HasOutput (l))", "if (0)"),
    (GLUE, "select: no PVS cull", "if (use_pvs && !visible[i])",
     "if (use_pvs && !visible[i] && 0)"),
    (GLUE, "select: r_novis ignored", "	if (!r_novis.integer && r_viewleaf && rtl_leafbits)",
     "	if (r_viewleaf && rtl_leafbits)"),
    (GLUE, "select: frustum boundary", "frustum[j].dist <= -l->radius)", "frustum[j].dist < -l->radius)"),
    (GLUE, "select: rounded ratio tie", "double\tscore;", "float\tscore;"),
    (GLUE, "select: rounded distance tie", "dist = RTL_ViewDistance (l->origin, r_origin);",
     "dist = (float)RTL_ViewDistance (l->origin, r_origin);"),
    (GLUE, "select: rank by distance only", "rank[n].score = (double)l->radius * l->viewfade / (dist > 1.0f ? dist : 1.0f);",
     "rank[n].score = 1.0f / (dist > 1.0f ? dist : 1.0f);"),
    (GLUE, "select: ignore fade", "rank[n].score = (double)l->radius * l->viewfade / (dist > 1.0f ? dist : 1.0f);",
     "rank[n].score = (double)l->radius / (dist > 1.0f ? dist : 1.0f);"),
    (GLUE, "select: near clamp", "rank[n].score = (double)l->radius * l->viewfade / (dist > 1.0f ? dist : 1.0f);",
     "rank[n].score = (double)l->radius * l->viewfade / (dist > 0.1f ? dist : 0.1f);"),
    (GLUE, "select: ties by index reversed", "	return a->light < b->light;",
     "	return a->light > b->light;"),
    (GLUE, "select: drops uncounted", "		rtl_stat_dropped = n - max;\n", ""),
    (GLUE, "select: ignores r_fullbright", "	return r_rtworld.integer != 0 && !r_fullbright.integer &&",
     "	return r_rtworld.integer != 0 &&"),
    (GLUE, "leaves: one side only", "			RTL_MarkLeaves (model, node->children[1], o, r, bits);\n", ""),
    (GLUE, "leaves: touching counts", "		if (d >= r)\n			node = node->children[0];",
     "		if (d >= r - 15.0f)\n			node = node->children[0];"),
    (GLUE, "leaves: solid marked", "	if (node->contents != CONTENTS_SOLID)\n	{\n		int	leaf",
     "	if (1)\n	{\n		int	leaf"),
    (GLUE, "leaves: no light PVS", "bits[j] &= lpvs[j];", "bits[j] |= lpvs[j];"),
    (GLUE, "minlight: post-rangescale", "m = rtl_world.minlight * RTL_RANGESCALE * (float)d_lightstylevalue[0]",
     "m = rtl_world.minlight * (float)d_lightstylevalue[0]"),
    (GLUE, "lit tint without a .lit", "	if (cl.worldmodel->haslit)\n	{\n		for", "	if (1)\n	{\n		for"),
    (GLUE, "lit tint repaints coloured lights", "if (l->flags & (RTL_COLORED | RTL_TORCHCOLOR | RTL_DARK))",
     "if (l->flags & RTL_DARK)"),
    (GLUE, "r_rtworld on by default", 'cvar_t	r_rtworld = {"r_rtworld", "0"', 'cvar_t	r_rtworld = {"r_rtworld", "1"'),
]


def run_all(cc, cxx, td):
    lit = check_term(cc, cxx, td)
    check_gather(cc, cxx, td)
    check_select(cc, cxx, td)
    check_pins()
    return lit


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
            lit = run_all(cc, cxx, td)
        except Fail as f:
            sys.exit("FAIL: realtime world term (#158 slice 2):\n" + str(f))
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
                if str(f).startswith(("does not build", "does not link")):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS realtime world term (#158 slice 2): RTLightTerm agrees with RTL_Contribution on 3004 cases "
          "(%d lit); the gather, the selection and the pins hold; %d mutants caught" % (lit, len(MUTANTS)))


if __name__ == "__main__":
    main()
