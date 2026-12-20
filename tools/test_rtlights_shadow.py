#!/usr/bin/env python3
"""The map's own lights cast shadows through the dynamic lights' cube maps (GitHub #158, slice 3).

Under r_rtworld, light.exe's TestLine -- the ray from a luxel to the light
that gave the baked map its shadows -- becomes a lookup into a depth cube
map drawn from the light (docs/design/realtime-lighting.md, section 7).  The
maps are gl_shadow.c's (#97), shared with the dynamic lights.  What is run
here, not read:

  take     SH_Select's choice, lifted and run: best score first, at most
           r_shadow_maxlights dynamic lights and r_rtworld_shadow_maps map
           lights, neither crowding out the other, within the array
  ensure   SH_EnsureTexture's size, lifted and run: the array holds both
           counts, clamped at SHADOW_MAX_MAPS (SH_GPU_MAX_MAPS under -gpu,
           whose depth targets take at most 255 layers), and halves its
           resolution rather than go past SH_MAX_BYTES
  maps     SH_MapLightMaps and SH_Key, lifted and run: map lights take maps
           only while r_rtworld shades with r_rtworld_shadows on, and are
           cached under their own key, never a dynamic light's
  casts    SH_AliasCasts, lifted and run: a map light takes no model's shadow
           (the compiler drew none, and the models keep the baked light)
  pins     the gather names map light n -2 - n; the candidate filter; the two
           budgets; the gate in R_Shadow_Prepare; the shader scales a map
           light's term by its map before summing it; the cvars

Then every mutant in MUTANTS must fail one of them.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SH = "engine/h2shared/gl_shadow.c"
SHH = "engine/h2shared/gl_shadow.h"
LC = "engine/h2shared/gl_lightcluster.c"
DLIGHT = "engine/shaders/world_dlight.inc"
DLS = "engine/shaders/dlshadow.inc"
EXT = ".github/workflows/extended.yml"
FILES = [SH, SHH, LC, DLIGHT, DLS, EXT]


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


def define(text, name):
    m = re.search(r"#define %s\s+(\S[^\n/]*)" % name, text)
    if not m:
        raise Fail("no #define %s" % name)
    return "#define %s %s\n" % (name, m.group(1).strip())


PRE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean; enum { false, true };
typedef float vec3_t[3];
typedef int GLint; typedef unsigned int GLuint; typedef unsigned int GLenum;
#define GL_FRAMEBUFFER_COMPLETE 1
#define GL_NONE 0
#define MAX_DLIGHTS 128
#define q_max(a,b) ((a) > (b) ? (a) : (b))
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define VectorSubtract(a,b,c) ((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])
typedef struct { int integer; } cvar_t;
typedef struct { int key; } dlight_t;
typedef struct entity_s entity_t; typedef struct { int dummy; } r_aliascaster_t;
dlight_t cl_dlights[MAX_DLIGHTS];
cvar_t r_shadow_maxlights, r_shadow_resolution, r_shadow_filter;
cvar_t r_rtworld_shadows, r_rtworld_shadow_maps;
static int shading, maxcube, gpu;
#define SH_GPU() gpu
int R_RTLights_Shading (void) { return shading; }
GLint R_MaxCubeMapSize (void) { return maxcube; }
"""

MAIN = r"""
static int take_fn (shcand_t *cand, int n, int sh_maps, int rtmaps)
{
	int i, take, ndl, nrt;
%(take)s
	return take;
}
static int ensure (int *outres)
{
%(ensure)s
	*outres = res;
	return maps;
}
static void show_take (const char *tag, int maxl, int sh_maps, int rtmaps)
{
	static const int ids[] = { -2, 1, 2, 3, -6, -7, -8, 4 };
	shcand_t c[8];
	int i, n;
	for (i = 0; i < 8; i++) { c[i].light = i; c[i].dlight = ids[i]; c[i].slot = -1; c[i].score = 8 - i; }
	r_shadow_maxlights.integer = maxl;
	n = take_fn (c, 8, sh_maps, rtmaps);
	printf ("%s", tag);
	for (i = 0; i < n; i++) printf (" %d", c[i].dlight);
	printf ("\n");
}
static void show_ensure (int maxl, int on, int rtmaps, int res)
{
	int r = -1, m;
	r_shadow_maxlights.integer = maxl; shading = on; r_rtworld_shadows.integer = 1;
	r_rtworld_shadow_maps.integer = rtmaps; r_shadow_resolution.integer = res;
	m = ensure (&r);
	printf ("E %d %d %d %d -> %d %d\n", maxl, on, rtmaps, res, m, m ? r : 0);
}
static shalias_t mk (int num)
{
	shalias_t a; memset (&a, 0, sizeof(a)); a.num = num;
	a.center[1] = 60; a.radius = 20;
	a.mins[0] = -13; a.mins[1] = 41; a.mins[2] = 2; a.maxs[0] = 13; a.maxs[1] = 79; a.maxs[2] = 36;
	return a;
}
int main (void)
{
	vec3_t L = {0, 0, 100};
	shalias_t a = mk (7);
	/* .04 and .05 round to the same float when added to 1e6.
	 * A larger offscreen light still comes after every visible one. */
	shcand_t rank[] = {
		{.light=0, .visible=1, .score=.04f},
		{.light=3, .visible=1, .score=.05f},
		{.light=1, .visible=0, .score=2.f},
		{.light=2, .visible=1, .score=.05f}
	};
	qsort (rank, 4, sizeof(rank[0]), SH_CompareScore);
	printf ("priority %d %d %d %d\n", rank[0].light, rank[1].light, rank[2].light, rank[3].light);
	maxcube = 16384;
	show_take ("T", 2, 5, 3);
	show_take ("U", 2, 3, 3);
	show_take ("V", 8, 64, 0);
	show_take ("W", 0, 64, 2);
	shading = 0; r_rtworld_shadows.integer = 1; r_rtworld_shadow_maps.integer = 56;
	printf ("M %d", SH_MapLightMaps ());
	shading = 1; printf (" %d", SH_MapLightMaps ());
	r_rtworld_shadows.integer = 0; printf (" %d", SH_MapLightMaps ());
	r_rtworld_shadows.integer = 1; r_rtworld_shadow_maps.integer = -3; printf (" %d\n", SH_MapLightMaps ());
	cl_dlights[3].key = 77;
	printf ("K %d %d\n", SH_Key (3), SH_Key (-5) == SH_KEY_MAPLIGHT);
	show_ensure (8, 1, 56, 128);
	show_ensure (8, 1, 56, 1024);
	show_ensure (16, 0, 56, 1024);
	show_ensure (8, 0, 56, 128);
	show_ensure (0, 0, 56, 128);
	show_ensure (-4, 1, 10, 256);
	maxcube = 256;
	show_ensure (8, 1, 8, 1024);
	maxcube = 16384; gpu = 1;
	show_ensure (8, 1, 56, 128);
	show_ensure (8, 1, 20, 128);
	gpu = 0;
	printf ("A %d %d %d\n", SH_AliasCasts (&a, L, 150, 0), SH_AliasCasts (&a, L, 150, SH_KEY_MAPLIGHT),
		SH_AliasCasts (&a, L, 150, 9));
	return 0;
}
"""

WANT = """priority 2 3 0 1
T -2 1 2 -6 -7
U -2 1 2
V 1 2 3 4
W -2 -6
M 0 56 0 0
K 77 1
E 8 1 56 128 -> 64 128
E 8 1 56 1024 -> 64 512
E 16 0 56 1024 -> 16 1024
E 8 0 56 128 -> 8 128
E 0 0 56 128 -> 0 0
E -4 1 10 256 -> 10 256
E 8 1 8 1024 -> 16 256
E 8 1 56 128 -> 42 128
E 8 1 20 128 -> 28 128
A 1 0 1
"""


def check_run(cc, td):
    sh = TEXTS[SH]
    sel = c_function(sh, "static void SH_Select (void)")
    m = re.search(r"\n(\tfor \(i = take = ndl = nrt = 0;.*?\n\t\}\n)", sel, re.S)
    if not m:
        raise Fail("SH_Select: no take loop `for (i = take = ndl = nrt = 0; ...)`")
    take = m.group(1)
    ens = c_function(sh, "static qboolean SH_EnsureTexture (void)")
    k = ens.find("\n\tif (sh_tex && (res")
    if k < 0:
        raise Fail("SH_EnsureTexture: no `if (sh_tex && (res` to cut the sizing at")
    ensure = ens[ens.find("{") + 1:k]
    struct = re.search(r"typedef struct \{[^{}]*\} shalias_t;", sh)
    if not struct:
        raise Fail("gl_shadow.c: no shalias_t")
    prog = (PRE + define(TEXTS[SHH], "SHADOW_MAX_MAPS") + define(sh, "SH_KEY_MAPLIGHT") +
            define(sh, "SH_MAX_BYTES") + define(sh, "SH_GPU_MAX_MAPS") + struct.group(0) + "\n" +
            re.search(r"typedef struct \{[^{}]*\} shcand_t;", sh).group(0) + "\n" +
            c_function(sh, "static int SH_CompareScore (const void *a, const void *b)") +
            c_function(sh, "static int SH_Key (int dlight)") +
            c_function(sh, "static int SH_MapLightMaps (void)") +
            c_function(sh, "static qboolean SH_AliasCasts (const shalias_t *a, const vec3_t org, float radius, int key)") +
            MAIN.replace("%(take)s", take).replace("%(ensure)s", ensure))
    src, exe = Path(td) / "sh.c", Path(td) / "sh"
    src.write_text(prog)
    r = subprocess.run([cc, "-std=gnu99", "-w", "-o", str(exe), str(src), "-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr[:1500])
    out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30).stdout
    if out != WANT:
        raise Fail("run: got\n%s\nwant\n%s" % (out, WANT))


def check_pins():
    sh, lc, dl, dls = TEXTS[SH], TEXTS[LC], TEXTS[DLIGHT], TEXTS[DLS]
    errors = []
    if "lc_src[lc_numlights++] = -2 - (int)(l - R_RTLights_Get (0));" not in lc:
        errors.append("GatherLights must name map light n -2 - n, the cache's identity for it")
    sel = c_function(sh, "static void SH_Select (void)")
    for p in ("if (!R_LightCluster_GetLight (i, org, &radius, &dlight) || dlight == -1)\n\t\t\tcontinue;",
              "if (dlight <= -2 && !rtmaps)\n\t\t\tcontinue;",
              "int\t\trtmaps = SH_MapLightMaps (), ndl, nrt;",
              "rtbudget = r_rtworld_shadow_updates.integer > 0 ? r_rtworld_shadow_updates.integer : MAX_DLIGHTS;",
              "int\t\t*left = cand[i].dlight >= 0 ? &budget : &rtbudget;",
              "if (*left <= 0)\n\t\t\tcontinue;",
              "(*left)--;",
              "sh_slots[s].key == key && sh_slots[s].frame != r_framecount)",
              "sl->key = key;"):
        if p not in sel:
            errors.append("SH_Select: missing `%s`" % p.replace("\n", "\\n").replace("\t", " "))
    if "(r_shadow_maxlights.integer > 0 || SH_MapLightMaps () > 0) && world_vao" not in sh:
        errors.append("R_Shadow_Prepare must run for map lights with r_shadow_maxlights 0")
    ga = c_function(sh, "static void SH_GatherAlias (const shcand_t *cand, int n)")
    if not re.search(r"R_LightCluster_GetLight \(cand\[j\]\.light, org, &radius, &dl\);\s*"
                     r"if \(dl <= -2\)\s*continue;", ga):
        errors.append("SH_GatherAlias must not gather models for a map light's reach")
    order = ["float t = RTLightTerm(", "if (shadowed && t != 0.0) t *= DlShadowFactor(i, wp, nw);",
             "vec3 c = t * LightStyles[int(Lights[i].rt.w)] * Lights[i].color;", "rtsum += c;"]
    pos = [dl.find(x) for x in order]
    if -1 in pos or pos != sorted(pos):
        errors.append("ClusteredDlight must scale a map light's term by its map before summing it")
    if "#define DLSHADOW_MAX_MAPS\t64" not in dls or \
            "int layer = (u_dlslayers[k >> 4][(k >> 2) & 3] >> (8 * (k & 3))) & 255;" not in dls:
        errors.append("dlshadow.inc must name 64 layers, eight bits each")
    for name, val in (("r_rtworld_shadows", "1"), ("r_rtworld_shadow_maps", "56"),
                      ("r_rtworld_shadow_updates", "16")):
        if not re.search(r'cvar_t\t%s = \{"%s", "%s", CVAR_ARCHIVE\};' % (name, name, val), sh):
            errors.append("%s must default to %s, archived" % (name, val))
        if "Cvar_RegisterVariable (&%s);" % name not in sh:
            errors.append("%s must be registered" % name)
    if "python3 tools/test_rtlights_shadow.py" not in TEXTS[EXT]:
        errors.append("extended.yml must run tools/test_rtlights_shadow.py")
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    (SH, "take: no dynamic cap", "cand[i].dlight >= 0 ? ndl >= r_shadow_maxlights.integer : nrt >= rtmaps",
     "cand[i].dlight >= 0 ? 0 : nrt >= rtmaps"),
    (SH, "take: no map cap", "cand[i].dlight >= 0 ? ndl >= r_shadow_maxlights.integer : nrt >= rtmaps",
     "cand[i].dlight >= 0 ? ndl >= r_shadow_maxlights.integer : 0"),
    (SH, "take: caps swapped", "cand[i].dlight >= 0 ? ndl >= r_shadow_maxlights.integer : nrt >= rtmaps",
     "cand[i].dlight >= 0 ? ndl >= rtmaps : nrt >= r_shadow_maxlights.integer"),
    (SH, "take: a capped kind ends the choice", "nrt >= rtmaps)\n\t\t\tcontinue;", "nrt >= rtmaps)\n\t\t\tbreak;"),
    (SH, "take: past the array", "i < n && take < sh_maps; i++", "i < n; i++"),
    (SH, "take: map lights counted as dynamic", "\t\tif (cand[i].dlight >= 0)\n\t\t\tndl++;",
     "\t\tif (cand[i].dlight >= -9)\n\t\t\tndl++;"),
    (SH, "maps: on without r_rtworld", "if (n <= 0 || !R_RTLights_Shading ())", "if (n <= 0)"),
    (SH, "maps: r_rtworld_shadows ignored",
     "int\tn = r_rtworld_shadows.integer ? r_rtworld_shadow_maps.integer : 0;",
     "int\tn = r_rtworld_shadow_maps.integer;"),
    (SH, "maps: negative count passes", "if (n <= 0 || !R_RTLights_Shading ())", "if (!R_RTLights_Shading ())"),
    (SH, "key: map lights share key 0", "return dlight >= 0 ? cl_dlights[dlight].key : SH_KEY_MAPLIGHT;",
     "return dlight >= 0 ? cl_dlights[dlight].key : 0;"),
    (SH, "ensure: array sized for dynamic lights only",
     "int\tmaps = q_max (r_shadow_maxlights.integer, 0) + SH_MapLightMaps ();",
     "int\tmaps = r_shadow_maxlights.integer;"),
    (SH, "ensure: negative maxlights subtracts",
     "int\tmaps = q_max (r_shadow_maxlights.integer, 0) + SH_MapLightMaps ();",
     "int\tmaps = r_shadow_maxlights.integer + SH_MapLightMaps ();"),
    (SH, "ensure: past SDL_GPU's 255 depth layers", "\tif (SH_GPU () && maps > SH_GPU_MAX_MAPS)\n\t\tmaps = SH_GPU_MAX_MAPS;\n", ""),
    (SH, "ensure: SDL_GPU cap at 43", "#define SH_GPU_MAX_MAPS\t42", "#define SH_GPU_MAX_MAPS\t43"),
    (SH, "ensure: no VRAM ceiling", "while (res > 16 && (double)maps", "while (0 && (double)maps"),
    (SH, "ensure: no hardware clamp",
     "\tif (maxsize > 0 && res > maxsize)\n\t\tres = maxsize;\n\t/* 64",
     "\t/* 64"),
    (SH, "casts: map lights take model shadows", "\tif (key == SH_KEY_MAPLIGHT)\n\t\treturn false;\n", ""),
    (SH, "select: map lights never candidates", "if (dlight <= -2 && !rtmaps)", "if (dlight <= -2)"),
    (SH, "select: one budget for both", "int\t\t*left = cand[i].dlight >= 0 ? &budget : &rtbudget;",
     "int\t\t*left = &budget;"),
    (SH, "select: rt budget unlimited by default",
     "rtbudget = r_rtworld_shadow_updates.integer > 0 ? r_rtworld_shadow_updates.integer : MAX_DLIGHTS;",
     "rtbudget = MAX_DLIGHTS;"),
    (SH, "select: budget never spent", "\t\t(*left)--;", "\t\t(void)left;"),
    (SH, "select: slot keyed by slot only", "sh_slots[s].key == key && sh_slots[s].frame != r_framecount)",
     "sh_slots[s].frame != r_framecount)"),
    (SH, "prepare: needs a dynamic map", "(r_shadow_maxlights.integer > 0 || SH_MapLightMaps () > 0) && world_vao",
     "r_shadow_maxlights.integer > 0 && world_vao"),
    (SH, "gatheralias: map lights gather models", "\t\t\tif (dl <= -2)\n\t\t\t\tcontinue;\t/* a map light takes no model's shadow */\n", ""),
    (SH, "default maps", '"r_rtworld_shadow_maps", "56"', '"r_rtworld_shadow_maps", "8"'),
    (SH, "default on", '"r_rtworld_shadows", "1"', '"r_rtworld_shadows", "0"'),
    (LC, "gather: every map light named -2", "lc_src[lc_numlights++] = -2 - (int)(l - R_RTLights_Get (0));",
     "lc_src[lc_numlights++] = -2;"),
    (DLIGHT, "shader: map lights unshadowed", "if (shadowed && t != 0.0) t *= DlShadowFactor(i, wp, nw);", ""),
    (DLS, "shader: four-bit layers", "int layer = (u_dlslayers[k >> 4][(k >> 2) & 3] >> (8 * (k & 3))) & 255;",
     "int layer = (u_dlslayers[k >> 4][(k >> 2) & 3] >> (8 * (k & 3))) & 15;"),
    (SHH, "header: 16 maps", "#define SHADOW_MAX_MAPS\t\t64", "#define SHADOW_MAX_MAPS\t\t16"),
]


def run_all(cc, td):
    check_run(cc, td)
    check_pins()


TEXTS = {}


def main():
    global TEXTS
    cc = shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: read(f) for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        TEXTS = dict(base)
        try:
            run_all(cc, td)
        except Fail as f:
            sys.exit("FAIL: realtime light shadows (#158 slice 3):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            TEXTS = dict(base)
            TEXTS[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, td)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS realtime light shadows (#158 slice 3): the choice, the array, the keys and the casters "
          "run as built; the pins hold; %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
