#!/usr/bin/env python3
"""What a map light's shadow map costs once it is drawn (GitHub #1307).

On sot's mill, r_rtworld 1 spent most of its frame redrawing three map
lights' cube maps every frame: a 1/x light reaching the whole map (4096
units, 18000 world surfaces) for the mill's wheels, and two torches inside
the windmill's turning sails.  Three changes, each run here, not read:

  casters  r_rtlights_parse.c, compiled verbatim: a brush entity casts a map
           light's shadow only when its lump marks it _shadow 1 (ericw-tools);
           Raven's light.exe and jsh2color traced the world model alone, so
           a lump without the key has no brush caster at all.  RTL_BrushCasts
           names them by model ("*n").
  gate     SH_EntityCasts, lifted and run: a map light takes no other brush
           entity's shadow; a dynamic light takes every one's, as before.
  faces    SH_EntityHash, lifted and run: one hash per cube face, of the
           casters drawn into that face (SH_FaceMask of the same box), so a
           caster that moves dirties the faces it was in and is in, no other.
  stale    SH_Stale, lifted and run: every face once the light moved past
           SH_SLOP or out of its radius band, else the faces whose hash moved.
  world    SH_WorldRuns, lifted and run with the BSP walk stubbed: a slot
           keeps its world runs for the origin, radius and world they were
           collected for, and walks again for any other.
  pins     SH_Select redraws only the stale faces, and only of a map drawn
           exactly where the light is; a new slot draws all six; a face's
           hash is stored only when it is redrawn; SH_CollectMap and
           SH_DrawMap skip the faces kept; the world runs die with the world
           VBO; the test is in extended.yml.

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
PARSE = "engine/h2shared/r_rtlights_parse.c"
RTH = "engine/h2shared/r_rtlights.h"
RTL = "engine/h2shared/gl_rtlights.c"
EXT = ".github/workflows/extended.yml"
FILES = [SH, PARSE, RTH, RTL, EXT]


class Fail(Exception):
    pass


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


def struct(text, name):
    m = re.search(r"typedef struct \{[^{}]*\} %s;" % name, text)
    if not m:
        raise Fail("no struct %s" % name)
    return m.group(0) + "\n"


def build(cc, td, name, sources, prog):
    src, exe = Path(td) / (name + ".c"), Path(td) / name
    src.write_text(prog)
    r = subprocess.run([cc, "-std=gnu99", "-w", "-I", str(Path(td)), "-o", str(exe), str(src)] +
                       sources + ["-lm"], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr[:1500])
    return subprocess.run([str(exe)], capture_output=True, text=True, timeout=30).stdout


# ------------------------------------------------------------------ casters

PARSE_MAIN = r"""
#include <stdio.h>
#include "r_rtlights.h"
static rtlight_t out[64];
static rtworld_t w;
static void show (const char *tag, const char *lump)
{
	static const char *names[] = { "*1", "*2", "*3", "*4", "*5", "*0", "*", "maps/x.bsp",
		"*4095", "*4096", "*-1", "15", "*1.bsp", "*+5", "* 1", "*4294967297", "*01", NULL };
	int i;
	RTL_ParseEntities (lump, 0, out, 64, &w);
	printf ("%s %d", tag, w.numcasters);
	for (i = 0; names[i]; i++)
		printf (" %d", RTL_BrushCasts (&w, names[i]));
	printf ("\n");
}
int main (void)
{
	show ("modern",
	      "{ \"classname\" \"worldspawn\" \"_minlight\" \"5\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*1\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"func_rotating\" \"model\" \"*2\" \"origin\" \"0 0 0\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*3\" \"_shadow\" \"0\" }\n"
	      "{ \"classname\" \"func_door\" \"model\" \"*4\" \"_shadow\" \"-1\" }\n"
	      "{ \"classname\" \"func_wall\" \"_shadow\" \"1\" \"model\" \"*5\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*4095\" \"_shadow\" \"2\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*4096\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*2.bsp\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*002\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*1\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"func_wall\" \"model\" \"*4095\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"info_null\" \"_shadow\" \"1\" }\n"
	      "{ \"classname\" \"light\" \"origin\" \"0 0 64\" \"light\" \"200\" }\n");
	show ("retail",
	      "{ \"classname\" \"worldspawn\" }\n"
	      "{ \"classname\" \"func_door\" \"model\" \"*1\" \"shadow\" \"1\" }\n"
	      "{ \"classname\" \"light\" \"origin\" \"0 0 64\" \"light\" \"200\" }\n");
	return 0;
}
"""

PARSE_WANT = """modern 3 1 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0
retail 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
"""


def check_casters(cc, td):
    for rel in (PARSE, RTH):
        (Path(td) / Path(rel).name).write_text(TEXTS[rel])
    out = build(cc, td, "casters", [str(Path(td) / "r_rtlights_parse.c")], PARSE_MAIN)
    if out != PARSE_WANT:
        raise Fail("casters: got\n%s\nwant\n%s" % (out, PARSE_WANT))


# ------------------------------------------------------------------ gl_shadow.c

PRE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef int qboolean; enum { false, true };
typedef float vec3_t[3];
typedef unsigned char byte;
typedef int GLsizei;
#define PITCH 0
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define VectorSubtract(a,b,c) ((c)[0]=(a)[0]-(b)[0],(c)[1]=(a)[1]-(b)[1],(c)[2]=(a)[2]-(b)[2])
#define VectorAdd(a,b,c) ((c)[0]=(a)[0]+(b)[0],(c)[1]=(a)[1]+(b)[1],(c)[2]=(a)[2]+(b)[2])
#define VectorCopy(a,b) ((b)[0]=(a)[0],(b)[1]=(a)[1],(b)[2]=(a)[2])
#define VectorCompare(v1,v2) (((v1)[0] == (v2)[0]) && ((v1)[1] == (v2)[1]) && ((v1)[2] == (v2)[2]))
enum { mod_brush, mod_alias };
#define EF_TRANSPARENT 1
typedef struct mnode_s { int dummy; } mnode_t;
typedef struct qmodel_s {
	char name[64]; int type, flags, nummodelsurfaces; float radius; vec3_t mins, maxs; mnode_t *nodes;
} qmodel_t;
#define SCALE_TYPE_MASKIN 24
#define SCALE_ORIGIN_MASKIN 96
typedef struct entity_s { qmodel_t *model; vec3_t origin, angles; int scale, drawflags; } entity_t;
typedef struct { int visible, translucent; } brush_render_state_t;
enum { BRUSH_SURFACE_REGULAR };
static brush_render_state_t R_BrushEntityRenderState (entity_t *e, int k, float a)
{ brush_render_state_t s = { 1, 0 }; return s; }
static float R_EntityDrawPitch (entity_t *e) { return e->angles[0]; }
static struct { qmodel_t *worldmodel; } cl;
static entity_t *cl_visedicts[16];
static int cl_numvisedicts;
static int R_RTLights_BrushCasts (const char *name) { return !strcmp (name, "*1"); }
typedef struct { qmodel_t *gm; int spins, pose0, pose1; float model[16], blend; } r_aliascaster_t;
static struct { float value; } r_shadow_bias;
static qboolean alias_on = true;
static qboolean SH_AliasOn (void) { return alias_on; }
static qboolean R_AliasShadowCaster (entity_t *e, r_aliascaster_t *c)
{
	c->gm = e->model;
	c->spins = e->model->flags != 0;
	c->model[0] = e->angles[1];
	memcpy (c->model + 12, e->origin, sizeof(vec3_t));
	return c->gm->type == mod_alias;
}
"""

SH_MAIN = r"""
static qmodel_t world, door, wall;
static entity_t ed, ew;
static void ent (entity_t *e, qmodel_t *m, float x, float y, float z, float yaw)
{
	e->model = m; e->origin[0] = x; e->origin[1] = y; e->origin[2] = z;
	e->angles[0] = e->angles[2] = 0; e->angles[1] = yaw;
}
static int changed (const unsigned int a[6], const unsigned int b[6])
{
	int f, m = 0;
	for (f = 0; f < 6; f++) if (a[f] != b[f]) m |= 1 << f;
	return m;
}
/* Which faces a move of `e` dirties for a light at L keyed `key`. */
static int move (int key, entity_t *e, float x, float y, float z, float yaw)
{
	vec3_t L = {0, 0, 0};
	unsigned int a[6], b[6];
	SH_EntityHash (L, 224, key, a);
	ent (e, e->model, x, y, z, yaw);
	SH_EntityHash (L, 224, key, b);
	return changed (a, b);
}
static void model (qmodel_t *m, const char *name)
{
	memset (m, 0, sizeof(*m)); strcpy (m->name, name); m->type = mod_brush; m->nummodelsurfaces = 6;
	m->radius = 15; m->mins[0] = m->mins[1] = m->mins[2] = -10; m->maxs[0] = m->maxs[1] = m->maxs[2] = 10;
}
/* SH_WorldRuns' collaborators: the walk and the runs. */
static int walks;
static void SH_MarkWorld (mnode_t *node, const vec3_t org, float radius) { walks++; sh_nlist = 3; }
static int SH_BuildRuns (int base, int f)
{
	int i;
	for (i = 0; i <= f; i++) { sh_counts[base + i] = 100 * walks + 10 * f + i; sh_offsets[base + i] = (const void *)(intptr_t)(f * 1000 + i); }
	return f + 1;
}
%(worldruns)s
static void showw (const char *tag, shworld_t *w)
{
	int f, i, ok = 1;
	for (f = 0; f < 6; f++)
		for (i = 0; i < w->count[f]; i++)
			if (w->offsets[w->first[f] + i] != (const void *)(intptr_t)(f * 1000 + i) || w->counts[w->first[f] + i] % 100 != 10 * f + i)
				ok = 0;
	printf ("%s walks %d first %d %d %d count %d %d gen %d ok %d\n", tag, walks, w->first[1], w->first[2], w->first[5],
		w->count[0], w->count[5], w->counts[0] / 100, ok);
}
int main (void)
{
	static shworld_t w;
	qmodel_t other = {0};
	shslot_t sl;
	unsigned int h[6];
	vec3_t L = {0, 0, 0}, P;
	int f;

	cl.worldmodel = &world;
	/* A stationary model occupies +X only. A bias edit must invalidate
	 * that face once, without disturbing the other five. */
	other.type = mod_alias;
	ent (&ed, &other, 100, 0, 0, 0);
	sh_nalias = 1;
	sh_alias[0].ent = &ed;
	sh_alias[0].center[0] = 100;
	sh_alias[0].mins[0] = 90;
	sh_alias[0].maxs[0] = 110;
	sh_alias[0].radius = 10;
	r_shadow_bias.value = 1;
	SH_EntityHash (L, 224, 5, h);
	r_shadow_bias.value = 2;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf ("bias %d", changed (h, sl.enthash));
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, h);
	printf (" stable %d\n", changed (h, sl.enthash));
	/* Ordinary rotations matter; a clock-driven pickup instead tracks
	 * origin and effective scaling, not the changing model matrix. */
	sh_alias[0].posed = false;
	ed.angles[1] = 45;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf ("rotate %d", changed (h, sl.enthash));
	other.flags = 1;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, h);
	ed.angles[1] = 90;
	ed.scale = 100;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf (" spin %d", changed (h, sl.enthash));
	ed.scale = 150;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, h);
	printf (" scale %d", changed (h, sl.enthash));
	ed.drawflags = 8;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf (" axes %d", changed (h, sl.enthash));
	ed.drawflags |= 32;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, h);
	printf (" pivot %d", changed (h, sl.enthash));
	ed.origin[0]++;
	sh_alias[0].posed = false;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf (" move %d\n", changed (h, sl.enthash));
	/* Switching off model shadows changes dynamic maps, not the
	 * brush-only map lights sharing the same cache. */
	SH_EntityHash (L, 224, SH_KEY_MAPLIGHT, h);
	alias_on = false;
	SH_EntityHash (L, 224, SH_KEY_MAPLIGHT, sl.enthash);
	printf ("map toggle %d", changed (h, sl.enthash));
	SH_EntityHash (L, 224, 5, h);
	alias_on = true;
	SH_EntityHash (L, 224, 5, sl.enthash);
	printf (" dynamic toggle %d\n", changed (h, sl.enthash));
	sh_nalias = 0;
	model (&door, "*2"); model (&wall, "*1");
	cl_visedicts[0] = &ed; cl_visedicts[1] = &ew; cl_numvisedicts = 2;
	ent (&ed, &door, 100, 0, 0, 0); ent (&ew, &wall, -300, 0, 0, 0);
	/* a dynamic light: the door is a caster, in +X only */
	printf ("H %d", move (5, &ed, 100, 5, 0, 0));
	printf (" %d", move (5, &ed, 100, 5, 0, 30));
	printf (" %d", move (5, &ed, 0, 100, 0, 30));
	printf (" %d", move (5, &ed, 0, 100, 0, 30));
	printf (" %d", move (5, &ed, 0, 0, 100, 30));
	printf (" %d", move (5, &ed, 0, 0, 400, 30));
	/* a map light: the door (no _shadow) is not, the wall (_shadow) is */
	ent (&ed, &door, 100, 0, 0, 0); ent (&ew, &wall, -100, 0, 0, 0);
	printf (" | %d", move (SH_KEY_MAPLIGHT, &ed, 0, 100, 0, 45));
	printf (" %d", move (SH_KEY_MAPLIGHT, &ew, -100, 0, -5, 0));
	printf (" %d", move (SH_KEY_MAPLIGHT, &ew, -100, 0, -5, 0));
	printf (" %d\n", move (7, &ed, 100, 0, 0, 0));

	/* SH_Stale about a slot drawn at L, radius 256 */
	memset (&sl, 0, sizeof(sl));
	VectorCopy (L, sl.origin); sl.radius = 256;
	SH_EntityHash (sl.origin, sl.radius, 5, h);
	for (f = 0; f < 6; f++) sl.enthash[f] = h[f];
	P[0] = 4; P[1] = 0; P[2] = 0;
	printf ("S %d %d", SH_Stale (&sl, L, 224, h), SH_Stale (&sl, P, 224, h));
	P[0] = 9; printf (" %d", SH_Stale (&sl, P, 224, h));
	printf (" %d %d %d", SH_Stale (&sl, L, 257, h), SH_Stale (&sl, L, 160, h), SH_Stale (&sl, L, 161, h));
	h[3] ^= 1; h[5] ^= 8;
	printf (" %d", SH_Stale (&sl, L, 224, h));
	P[0] = 4; printf (" %d\n", SH_Stale (&sl, P, 224, h));

	/* SH_WorldRuns: kept for the same origin, radius and world */
	sh_counts = malloc (64 * sizeof(GLsizei)); sh_offsets = malloc (64 * sizeof(void *));
	/* Interleave the high bytes so sorting only the low 16 bits fails
	 * on large worlds. Include the insertion/radix crossover. */
	{
		int n, j;
		for (n = 0; n <= 64; n++)
		{
			sh_nlist = n;
			for (j = 0; j < n; j++)
				sh_list[j] = (n - j - 1) * 65535;
			sh_nsurf = 64 * 65535;
			SH_OrderCasters ();
			for (j = 0; j < n; j++)
				if (sh_list[j] != j * 65535)
					return 1;
			sh_nsurf = 65536;
			for (j = 0; j < n; j++)
				sh_list[j] = 65535 - j * 255;
			SH_OrderCasters ();
			for (j = 0; j < n; j++)
				if (sh_list[j] != 65535 - (n - j - 1) * 255)
					return 1;
		}
	}
	sh_model = &world;
	SH_WorldRuns (&w, L, 256); showw ("W1", &w);
	SH_WorldRuns (&w, L, 256); showw ("W2", &w);
	SH_WorldRuns (&w, L, 288); showw ("W3", &w);
	P[0] = 0.5f; P[1] = 0; P[2] = 0;
	SH_WorldRuns (&w, P, 288); showw ("W4", &w);
	SH_WorldRuns (&w, P, 288); showw ("W5", &w);
	sh_model = &other;
	SH_WorldRuns (&w, P, 288); showw ("W6", &w);
	return 0;
}
"""

SH_WANT = """bias 1 stable 0
rotate 1 spin 0 scale 1 axes 1 pivot 1 move 1
map toggle 0 dynamic toggle 63
H 1 1 5 0 20 16 | 0 2 0 5
S 0 0 63 63 63 0 40 40
W1 walks 1 first 1 3 15 count 1 6 gen 1 ok 1
W2 walks 1 first 1 3 15 count 1 6 gen 1 ok 1
W3 walks 2 first 1 3 15 count 1 6 gen 2 ok 1
W4 walks 3 first 1 3 15 count 1 6 gen 3 ok 1
W5 walks 3 first 1 3 15 count 1 6 gen 3 ok 1
W6 walks 4 first 1 3 15 count 1 6 gen 4 ok 1
"""


def check_shadow(cc, td):
    sh = TEXTS[SH]
    axes = re.search(r"static const signed char sh_faceaxes\[6\]\[3\]\[3\] = \{.*?\n\};\n", sh, re.S)
    if not axes:
        raise Fail("gl_shadow.c: no sh_faceaxes")
    worldruns = c_function(sh, "static qboolean SH_WorldRuns (shworld_t *w, const vec3_t org, float radius)")
    prog = (PRE + "".join(define(sh, d) for d in ("SH_KEY_MAPLIGHT", "SH_SLOP", "SH_RBAND", "SH_ALL_FACES")) +
            axes.group(0) + struct(sh, "shslot_t") + struct(sh, "shalias_t") + struct(sh, "shworld_t") +
            "static shalias_t sh_alias[4]; static int sh_nalias;\n" +
            c_function(sh, "static unsigned int SH_Fnv (unsigned int h, const void *p, size_t n)") +
            c_function(sh, "static qboolean SH_AliasCasts (const shalias_t *a, const vec3_t org, float radius, int key)") +
            c_function(sh, "static qboolean SH_AliasPosed (shalias_t *a)") +
            "static qmodel_t *sh_model; static int sh_nlist, sh_nsurf; static int sh_list[64];\n"
            "static GLsizei *sh_counts; static const void **sh_offsets;\n" +
            c_function(sh, "static void SH_OrderCasters (void)") +
            c_function(sh, "static void SH_AliasBox (const shalias_t *a, vec3_t lo, vec3_t hi)") +
            c_function(sh, "static qboolean SH_SphereBox (const vec3_t org, float radius, const float *mins, const float *maxs)") +
            c_function(sh, "static int SH_FaceMask (const vec3_t org, const float *mins, const float *maxs)") +
            c_function(sh, "static qboolean SH_EntityCasts (entity_t *e, const vec3_t org, float radius, int key,\n"
                           "\t\t\t\tvec3_t mins, vec3_t maxs)") +
            c_function(sh, "static void SH_EntityHash (const vec3_t org, float radius, int key, unsigned int h[6])") +
            c_function(sh, "static int SH_Stale (const shslot_t *s, const float *org, float radius, const unsigned int hash[6])") +
            SH_MAIN.replace("%(worldruns)s", worldruns))
    out = build(cc, td, "shadow", [], prog)
    if out != SH_WANT:
        raise Fail("shadow: got\n%s\nwant\n%s" % (out, SH_WANT))


def check_pins():
    sh, rtl = TEXTS[SH], TEXTS[RTL]
    errors = []
    sel = c_function(sh, "static void SH_Select (void)")
    for p in ("SH_EntityHash (sl->origin, sl->radius, sl->key, hash);\n\t\t\tif (!nocache)\n\t\t\t{\n"
              "\t\t\t\tredraw = SH_Stale (sl, org, radius, hash);\n\t\t\t\tif (!redraw)\n\t\t\t\t\tcontinue;",
              "else if (!VectorCompare (org, sl->origin) || mapr != sl->radius)\n\t\t\t\tredraw = SH_ALL_FACES;",
              "if (cand[i].slot < 0)\n\t\t{\n\t\t\tint best = -1;\n\n\t\t\tredraw = SH_ALL_FACES;",
              "SH_EntityHash (org, mapr, key, hash);\n\t\tif (!SH_CollectMap (cand[i].slot, org, mapr, key, redraw, &complete))",
              "for (f = 0; f < 6; f++)\n\t\t\tif (redraw & (1 << f))\n"
              "\t\t\t\tsl->enthash[f] = complete ? hash[f] : ~hash[f];"):
        if p not in sel:
            errors.append("SH_Select: missing `%s`" % p.replace("\n", "\\n").replace("\t", " "))
    cm = c_function(sh, "static qboolean SH_CollectMap (int slot, const vec3_t org, float radius, int key, int redraw,\n"
                        "\t\t\t       qboolean *complete)")
    for p in ("!SH_WorldRuns (&sh_world[slot], org, radius)", "d->faces = redraw;",
              "d->wcount[f] = (redraw & (1 << f)) ? sh_world[slot].count[f] : 0;",
              "faces = SH_FaceMask (org, emins, emaxs) & redraw;", "faces = SH_FaceMask (org, lo, hi) & redraw;"):
        if p not in cm:
            errors.append("SH_CollectMap: missing `%s`" % p)
    dm = c_function(sh, "static void SH_DrawMap (const shdraw_t *d)")
    for p in ("if (!(d->faces & (1 << f)))\n\t\t\tcontinue;",
              "&sh_world[slot].counts[d->wfirst[f]]", "&sh_world[slot].offsets[d->wfirst[f]]"):
        if p not in dm:
            errors.append("SH_DrawMap: missing `%s`" % p.replace("\n", "\\n").replace("\t", " "))
    for fn in ("static void SH_FreeTexture (void)", "static void SH_FreeSurfaces (void)"):
        if "SH_FreeWorldRuns ();" not in c_function(sh, fn):
            errors.append("%s must drop the world runs: they index the world VBO" % fn)
    if "return rtl_model != NULL && rtl_model == cl.worldmodel && RTL_BrushCasts (&rtl_world, name);" not in rtl:
        errors.append("R_RTLights_BrushCasts must answer for this world's lump only")
    if "python3 tools/test_rtlights_cost.py" not in TEXTS[EXT]:
        errors.append("extended.yml must run tools/test_rtlights_cost.py")
    if errors:
        raise Fail("pins:\n  " + "\n  ".join(errors))


MUTANTS = [
    (SH, "faces: stale alias depth after bias edit",
     "h = SH_Fnv (h, &r_shadow_bias.value, sizeof(r_shadow_bias.value));", ""),
    (PARSE, "casters: _shadow 0 casts", "e->shadow = RTL_Number (value) > 0.0f;", "e->shadow = 1;"),
    (PARSE, "casters: no model read", "e->submodel = RTL_Submodel (value);", "e->submodel = 1;"),
    (PARSE, "casters: count repeated models twice", "if (!(*bits & mask))", "if (1)"),
    (PARSE, "casters: past the bit set", "if (n >= RTL_MAX_SUBMODELS)", "if (n > RTL_MAX_SUBMODELS)"),
    (PARSE, "casters: accept numeric prefix", "if (*name < '0' || *name > '9')\n\t\t\treturn 0;",
     "if (*name < '0' || *name > '9')\n\t\t\treturn n;"),
    (PARSE, "casters: name not a submodel", "if (!name || name[0] != '*')", "if (!name)"),
    (PARSE, "casters: accept padded aliases", "if (name[1] == '0')", "if (0)"),
    (SH, "gate: map lights take every brush shadow",
     "\tif (key == SH_KEY_MAPLIGHT && !R_RTLights_BrushCasts (m->name))\n\t\treturn false;\n", ""),
    (SH, "gate: dynamic lights lose brush shadows",
     "if (key == SH_KEY_MAPLIGHT && !R_RTLights_BrushCasts (m->name))", "if (!R_RTLights_BrushCasts (m->name))"),
    (SH, "faces: one hash for every face",
     "\t\tfor (f = 0; f < 6; f++)\n\t\t\tif (faces & (1 << f))\n\t\t\t\tfor (k = 0; k < 7; k++)",
     "\t\tfor (f = 0; f < 6; f++)\n\t\t\tif (faces | 1)\n\t\t\t\tfor (k = 0; k < 7; k++)"),
    (SH, "faces: angles not hashed", "memcpy (&w[4 + k], k == PITCH ? &pitch : &e->angles[k], sizeof(float));",
     "memset (&w[4 + k], 0, sizeof(float));"),
    (SH, "stale: slop ignored", "if (!(DotProduct (d, d) <= SH_SLOP * SH_SLOP &&",
     "if (!(DotProduct (d, d) <= 1e9f &&"),
    (SH, "stale: radius band ignored", "radius <= s->radius && radius > s->radius - SH_RBAND))",
     "radius <= s->radius))"),
    (SH, "stale: a moved caster redraws every face", "\t\tif (hash[f] != s->enthash[f])\n\t\t\tfaces |= 1 << f;",
     "\t\tif (hash[f] != s->enthash[f])\n\t\t\tfaces = SH_ALL_FACES;"),
    (SH, "world: kept for another radius",
     "if (w->model == sh_model && VectorCompare (w->org, org) && w->radius == radius)",
     "if (w->model == sh_model && VectorCompare (w->org, org))"),
    (SH, "world: kept for another world",
     "if (w->model == sh_model && VectorCompare (w->org, org) && w->radius == radius)",
     "if (w->model && VectorCompare (w->org, org) && w->radius == radius)"),
    (SH, "world: never kept", "\t\treturn true;\n\tw->model = NULL;", "\t\t;\n\tw->model = NULL;"),
    (SH, "select: partial redraw of a moved light",
     "\t\t\telse if (!VectorCompare (org, sl->origin) || mapr != sl->radius)\n\t\t\t\tredraw = SH_ALL_FACES;\n", ""),
    (SH, "select: a new slot drawn partly", "\t\t\tint best = -1;\n\n\t\t\tredraw = SH_ALL_FACES;\n",
     "\t\t\tint best = -1;\n\n"),
    (SH, "select: a kept face takes the new hash", "\t\t\tif (redraw & (1 << f))\n\t\t\t\tsl->enthash[f]",
     "\t\t\tif (redraw | 1)\n\t\t\t\tsl->enthash[f]"),
    (SH, "draw: every face redrawn", "\t\tif (!(d->faces & (1 << f)))\n\t\t\tcontinue;\t/* its casters are as it was drawn with */\n", ""),
    (SH, "collect: kept faces get world runs", "d->wcount[f] = (redraw & (1 << f)) ? sh_world[slot].count[f] : 0;",
     "d->wcount[f] = sh_world[slot].count[f];"),
    (SH, "vid_restart keeps stale world runs", "\tSH_FreeWorldRuns ();\t/* vid_restart rebuilds the world VBO they index */\n", ""),
]


def run_all(cc, td):
    check_casters(cc, td)
    check_shadow(cc, td)
    check_pins()


TEXTS = {}


def main():
    global TEXTS
    cc = shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: (ROOT / f).read_text() for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        TEXTS = dict(base)
        try:
            run_all(cc, td)
        except Fail as f:
            sys.exit("FAIL: map-light shadow cost (#1307):\n" + str(f))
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
    print("PASS map-light shadow cost (#1307): brush casters, per-face hashes, stale faces and kept "
          "world runs run as built; the pins hold; %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
