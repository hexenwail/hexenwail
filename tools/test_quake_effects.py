#!/usr/bin/env python3
"""The 2021 Quake rerelease's quad and pent lights, as Ironwail draws them (#1291).

The rerelease's progs sets effects 16 (EF_QUADLIGHT) and 32 (EF_PENTALIGHT)
on a powered-up player.  Ironwail (d5979e28) draws them as a blue and a red
light, but only for the rerelease's progs: PR_FindSupportedEffects keeps
16, 32 and 64 only when the progs defines EF_QUADLIGHT 16 and EF_PENTLIGHT
or EF_PENTALIGHT 32, and every other progs' effects go out with them masked
(Arcane Dimensions uses 32 for explosions).  Hexen II reads the same bits
as EF_DARKLIGHT, EF_DARKFIELD and EF_LIGHT, so engine/h2shared/quake_effects.h
decides by entity which reading applies.  This checks:

  - the whole path, server mask then client reading, against Ironwail's
    result, for the rerelease's and another Quake progs, in pure Quake,
    quake-player and cross, on Quake's entities and on Hexen II's (which
    keep Hexen II's meanings);
  - PR_QuakeOwnsEdict and SV_SendClientMessagesQuake, compiled from
    pr_edict.c against stubs: what the send sees, that every entity gets
    its own effects back after it, that a bit the send clears stays
    cleared, and that Hexen II's progs are untouched;
  - PR_BindQuakeABI's rerelease test, compiled: Ironwail's three globals;
  - the wiring: both hosts send through SV_SendClientMessagesQuake, and
    the client draws Ironwail's colours where QuakeEffects_ClientLights
    says, leaving Hexen II's EF_DARKLIGHT and EF_DARKFIELD the rest.

Every check is run against mutants too, and each must be caught.  Live
verification with the rerelease's own progs is still owed (#1291).
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
H2S = ROOT / "engine/h2shared"
FILES = {
    "hdr": H2S / "quake_effects.h",
    "edict": H2S / "pr_edict.c",
    "abi": H2S / "pr_quake_abi.h",
    "cl": ROOT / "engine/rust/cl_entities/tests/cl_main.c",  # check-rust-cl-entities.sh oracle
    "host": ROOT / "engine/rust/src/host_render.rs",
    "svhost": ROOT / "engine/rust/src/host_frame.rs",
    "frame": ROOT / "engine/hexen2/host_vm.inc",
}

# Hexen II's client bits (gl_model.h) and what the path should draw.
PATH_MAIN = r"""
#include <stdio.h>
#include "quake_effects.h"
#define EF_DARKLIGHT 16
#define EF_DARKFIELD 32
#define EF_LIGHT 64
enum { BLUE = 1, RED = 2, DARK = 4, DARKFIELD = 8, TORCH = 16 };
static int fails;
/* what the client draws for an entity: the server's mask (Quake's entities
 * only) then cl_main.c's reading */
static int drawn (int mode, int entnum, int quake_entity, int qex, int effects)
{
	int wire = quake_entity ? QuakeEffects_Wire (effects, qex, QuakeEffects_ClientLights (mode, entnum, 4)) : effects;
	int q = QuakeEffects_ClientLights (mode, entnum, 4) ? wire & (QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT) : 0;
	int h = wire & ~q, out = 0;
	if (q & QEX_EF_QUADLIGHT) out |= BLUE;
	if (q & QEX_EF_PENTALIGHT) out |= RED;
	if (h & EF_DARKLIGHT) out |= DARK;
	if (h & EF_DARKFIELD) out |= DARKFIELD;
	if (h & EF_LIGHT) out |= TORCH;
	return out;
}
#define CHECK(got, want, what) do { int g = (got); if (g != (want)) { printf ("FAIL %s: %d, want %d\n", what, g, want); fails++; } } while (0)
int main (void)
{
	/* pure Quake: every entity is Quake's */
	CHECK (drawn (2, 1, 1, 1, 16), BLUE, "rerelease quad in pure Quake is Ironwail's blue");
	CHECK (drawn (2, 1, 1, 1, 32), RED, "rerelease pent in pure Quake is Ironwail's red");
	CHECK (drawn (2, 1, 1, 1, 48 | 8), BLUE | RED, "both, with EF_DIMLIGHT left alone");
	CHECK (drawn (2, 30, 1, 1, 16), BLUE, "any entity in pure Quake");
	CHECK (drawn (2, 30, 1, 1, 64), 0, "rerelease candlelight: Ironwail's client draws none");
	CHECK (drawn (2, 30, 1, 0, 32), 0, "another Quake progs' bit 32 (Arcane Dimensions) is masked");
	CHECK (drawn (2, 1, 1, 0, 16), 0, "another Quake progs' bit 16 is masked");
	CHECK (drawn (2, 1, 1, 0, 64), 0, "another Quake progs' bit 64 is masked");
	/* quake-player: the players are Quake's, the rest Hexen II's */
	CHECK (drawn (4, 1, 1, 1, 16), BLUE, "the Quake player's quad");
	CHECK (drawn (4, 4, 1, 1, 32), RED, "the Quake player's pent, last client");
	CHECK (drawn (4, 1, 1, 0, 16), 0, "another Quake progs' player: masked");
	CHECK (drawn (4, 9, 0, 1, 16), DARK, "a Hexen II monster keeps EF_DARKLIGHT");
	CHECK (drawn (4, 9, 0, 1, 32), DARKFIELD, "a Hexen II monster keeps EF_DARKFIELD");
	CHECK (drawn (4, 9, 0, 1, 64), TORCH, "a Hexen II torch keeps EF_LIGHT");
	CHECK (drawn (4, 9, 1, 1, 16), 0, "a Quake missile cannot be told apart, so masked");
	CHECK (drawn (4, 5, 1, 1, 16), 0, "past maxclients is no player");
	/* cross: Hexen II's players, Quake's monsters */
	CHECK (drawn (3, 1, 0, 1, 16), DARK, "a Hexen II player keeps EF_DARKLIGHT");
	CHECK (drawn (3, 1, 0, 1, 64), TORCH, "a Hexen II player keeps EF_LIGHT");
	CHECK (drawn (3, 9, 1, 1, 16), 0, "a Quake monster's 16 is masked");
	CHECK (drawn (3, 9, 1, 0, 32), 0, "another Quake progs' monster: masked");
	/* Hexen II's own game and the Quake maps mode */
	CHECK (drawn (0, 1, 0, 0, 16 | 32 | 64), DARK | DARKFIELD | TORCH, "Hexen II unchanged");
	CHECK (drawn (1, 1, 0, 0, 16 | 32 | 64), DARK | DARKFIELD | TORCH, "Quake maps mode unchanged");
	CHECK (drawn (2, 0, 1, 1, 16), 0, "the world is no entity to light");
	return fails != 0;
}
"""

SEND_MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef int func_t;
typedef struct { float effects; func_t think, touch; } entvars_t;
typedef struct { qboolean free; entvars_t v; } edict_t;
typedef struct { unsigned short crc; } dprograms_t;
static dprograms_t quakeprogs = { 5927 }, h2progs = { 54 }, crossprogs = { 54 };
static dprograms_t *progs, *pr_qplayer_image, *pr_cross_image;
static int pr_cross_first = 100;
static edict_t edicts[8];
static struct { int num_edicts; } sv = { 8 };
static struct { int maxclients; } svs = { 2 };
static int mode;
static int FS_QuakeMode (void) { return mode; }
#define EDICT_NUM(n) (&edicts[n])
static void Sys_Error (const char *f, ...) { (void) f; exit (3); }
static qboolean PR_TwoImages (void) { return progs && (progs == pr_cross_image || progs == pr_qplayer_image); }
static qboolean pr_quake_qex_effects;
#include "quake_effects.h"
static float seen[8];
static void SV_SendClientMessages (void)
{
	int i;
	for (i = 0; i < 8; i++)
	{
		seen[i] = edicts[i].v.effects;
		edicts[i].v.effects = (float) ((int) edicts[i].v.effects & ~2);	/* SV_CleanupEnts */
	}
}
@OWNS@
@SEND@
static int fails;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s\n", what); fails++; } } while (0)
static void set (int i, float effects, func_t think, func_t touch, qboolean freed)
{
	edicts[i].v.effects = effects; edicts[i].v.think = think; edicts[i].v.touch = touch; edicts[i].free = freed;
}
int main (void)
{
	int round;
	for (round = 0; round < 2; round++)	/* the buffers grow once, then are reused */
	{
	/* pure Quake, the rerelease */
	progs = &quakeprogs; pr_qplayer_image = pr_cross_image = NULL; mode = 2; pr_quake_qex_effects = true;
	set (1, 16 | 8, 0, 0, false);
	set (2, 64 | 2, 0, 0, false);
	set (3, 64, 0, 0, true);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 24, "pure Quake rerelease: quad goes out");
	CHECK (seen[2] == 2, "candlelight never goes out");
	CHECK (seen[3] == 64, "a free edict is left alone");
	CHECK (edicts[1].v.effects == 24, "the quad comes back");
	CHECK (edicts[2].v.effects == 64, "candlelight comes back, the muzzle flash the send cleared does not");
	/* pure Quake, another progs */
	pr_quake_qex_effects = false;
	set (1, 16 | 32 | 4, 0, 0, false);
	set (2, 64.0f, 0, 0, false);
	set (3, 0, 0, 0, false);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 4 && seen[2] == 0, "another Quake progs: 16, 32 and 64 masked");
	CHECK (edicts[1].v.effects == 52 && edicts[2].v.effects == 64, "and given back");
	/* quake-player */
	progs = pr_qplayer_image = &crossprogs; mode = 4; pr_quake_qex_effects = true;
	set (1, 16, 0, 0, false);
	set (2, 32, 0, 0, false);
	set (3, 16, 50, 150, false);
	set (4, 16, 150, 50, false);
	set (5, 32, 0, 150, false);
	set (6, 64, 0, 0, false);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 16 && seen[2] == 32, "the Quake players' lights go out");
	CHECK (seen[3] == 16, "an entity Hexen II thinks for keeps 16");
	CHECK (seen[4] == 0, "an entity Quake thinks for is masked");
	CHECK (seen[5] == 0, "with no think, a Quake touch decides");
	CHECK (seen[6] == 64, "an entity with no Quake function is Hexen II's");
	CHECK (edicts[4].v.effects == 16 && edicts[5].v.effects == 32, "given back");
	pr_quake_qex_effects = false;
	set (1, 16, 0, 0, false);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 0, "another Quake progs' player: masked");
	pr_quake_qex_effects = true;
	/* cross */
	pr_qplayer_image = NULL; progs = pr_cross_image = &crossprogs; mode = 3;
	set (1, 16, 0, 0, false);
	set (3, 16, 150, 0, false);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 16, "a Hexen II player in cross keeps 16");
	CHECK (seen[3] == 0, "a Quake monster in cross is masked");
	/* Hexen II */
	pr_cross_image = NULL; progs = &h2progs; mode = 0;
	set (1, 16 | 32 | 64, 150, 150, false);
	SV_SendClientMessagesQuake ();
	CHECK (seen[1] == 112, "Hexen II's progs are untouched");
	}
	return fails != 0;
}
"""

GLOBAL_MAIN = r"""
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
enum { ev_void, ev_string, ev_float };
#define DEF_SAVEGLOBAL (1<<15)
typedef struct { unsigned short type, ofs; const char *name; } ddef_t;
static float globals[8];
#define G_FLOAT(o) globals[o]
static ddef_t defs[4];
static int ndefs;
static const ddef_t *ED_FindGlobal (const char *name)
{
	int i;
	for (i = 0; i < ndefs; i++)
		if (!strcmp (defs[i].name, name))
			return &defs[i];
	return NULL;
}
#include "quake_effects.h"
static qboolean pr_quake_qex_effects;
@HAS@
static void detect (void)
{
	@RULE@
}
static int fails;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s\n", what); fails++; } } while (0)
static void def (int i, const char *name, int type, float v) { defs[i].name = name; defs[i].type = type; defs[i].ofs = i; globals[i] = v; }
int main (void)
{
	ndefs = 2; def (0, "EF_QUADLIGHT", ev_float, 16); def (1, "EF_PENTALIGHT", ev_float, 32);
	detect (); CHECK (pr_quake_qex_effects, "the rerelease's defs.qc");
	def (1, "EF_PENTLIGHT", ev_float | DEF_SAVEGLOBAL, 32);
	detect (); CHECK (pr_quake_qex_effects, "EF_PENTLIGHT, a saved global");
	def (1, "EF_PENTALIGHT", ev_float, 64);
	detect (); CHECK (!pr_quake_qex_effects, "EF_PENTALIGHT not 32");
	def (1, "EF_PENTALIGHT", ev_float, 32); def (0, "EF_QUADLIGHT", ev_float, 8);
	detect (); CHECK (!pr_quake_qex_effects, "EF_QUADLIGHT not 16");
	def (0, "EF_QUADLIGHT", ev_string, 16);
	detect (); CHECK (!pr_quake_qex_effects, "EF_QUADLIGHT not a float");
	ndefs = 1; def (0, "EF_QUADLIGHT", ev_float, 16);
	detect (); CHECK (!pr_quake_qex_effects, "no pent global");
	ndefs = 0;
	detect (); CHECK (!pr_quake_qex_effects, "id's 1996 progs");
	return fails != 0;
}
"""


def function(text, signature):
    start = re.search(re.escape(signature) + r"[^{;]*\{", text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def compile_run(cc, td, name, prog, hdr):
    d = Path(td)
    (d / "quake_effects.h").write_text(hdr)
    (d / (name + ".c")).write_text(prog)
    exe = d / name
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-w", "-I", str(d), "-o", str(exe), str(d / (name + ".c"))],
                       capture_output=True, text=True)
    if r.returncode:
        return "%s: compile failed:\n%s%s" % (name, r.stdout, r.stderr[-3000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return (r.stdout or "%s failed (%d)" % (name, r.returncode)) if r.returncode else None


def source_checks(src):
    errs = []
    cl = src["cl"]
    if not re.search(r"qexlights = QuakeEffects_ClientLights \(FS_QuakeMode \(\), i, cl\.maxclients\) \?\s*"
                     r"ent->effects & \(QEX_EF_QUADLIGHT \| QEX_EF_PENTALIGHT\) : 0;\s*"
                     r"effects = ent->effects & ~qexlights;", cl):
        errs.append("the client does not pick the rerelease's reading by entity")
    if "if (effects & EF_DARKFIELD)" not in cl or "if ((effects & EF_DARKLIGHT) && !nodlight)" not in cl:
        errs.append("EF_DARKFIELD / EF_DARKLIGHT still read the rerelease's bits")
    for bit, rgb in (("QUADLIGHT", ("0.25", "0.25", "1.0")), ("PENTALIGHT", ("1.0", "0.25", "0.25"))):
        m = re.search(r"if \(\(qexlights & QEX_EF_%s\) && !nodlight\)\s*\{(.*?)\}" % bit, cl, re.S)
        body = m.group(1) if m else ""
        want = "dl->color[0] = %s;\n\t\t\tdl->color[1] = %s;\n\t\t\tdl->color[2] = %s;" % rgb
        if want not in body or "dl->radius = (200 + (rand() & 31)) * gl_flashintensity.value;" not in body \
                or "dl->die = cl.time + 0.001;" not in body:
            errs.append("the %s light is not Ironwail's" % bit.lower())
    if "SV_SendClientMessages()" in src["host"] or "drive(Schedule::listen(" not in src["host"]:
        errs.append("listen host bypasses the Quake frame")
    if "Action::Send => SV_SendClientMessagesQuake()," not in src["svhost"] or "SV_SendClientMessages()" in src["svhost"]:
        errs.append("dedicated server bypasses the Quake effects mask")
    if "Action::Send => Host_TrySendQuake()," not in src["svhost"] or "HOST_CALLBACK (SV_SendClientMessagesQuake ());" not in src["frame"]:
        errs.append("the shared frame does not apply the Quake effects mask")
    if "pr_quake_qex_effects = false;" not in function(src["edict"], "void PR_LoadProgs (void)"):
        errs.append("a new progs keeps the last one's rerelease test")
    return errs


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    err = compile_run(cc, td, "path", PATH_MAIN, src["hdr"])
    if err:
        return err
    try:
        owns = function(src["edict"], "static qboolean PR_QuakeOwnsEdict (")
        send = function(src["edict"], "void SV_SendClientMessagesQuake (void)")
        has = function(src["abi"], "static qboolean PR_QuakeHasGlobal (")
        rule = re.search(r"pr_quake_qex_effects = PR_QuakeHasGlobal.*?;", src["abi"], re.S).group(0)
    except (AttributeError, ValueError):
        return "the server side is not where the harness looks"
    err = compile_run(cc, td, "send", SEND_MAIN.replace("@OWNS@", owns).replace("@SEND@", send), src["hdr"])
    if err:
        return err
    return compile_run(cc, td, "global", GLOBAL_MAIN.replace("@HAS@", has).replace("@RULE@", rule), src["hdr"])


MUTANTS = [
    ("candlelight goes out", "hdr", "#define\tQEX_EF_ALL\t\t(QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT | QEX_EF_CANDLELIGHT)",
     "#define\tQEX_EF_ALL\t\t(QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT)", 1),
    ("lights for any progs", "hdr", "int keep = qex && drawn ?", "int keep = drawn ?", 1),
    ("lights where the client cannot tell", "hdr", "int keep = qex && drawn ?", "int keep = qex ?", 1),
    ("no lights at all", "hdr", "QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT : 0;", "0 : 0;", 1),
    ("every entity in quake-player", "hdr", "return entnum >= 1 && entnum <= maxclients;", "return entnum >= 1;", 1),
    ("off by one past maxclients", "hdr", "entnum <= maxclients;", "entnum <= maxclients + 1;", 1),
    ("cross draws the lights", "hdr", "\treturn 0;\n}", "\treturn entnum > 0;\n}", 1),
    ("the world lights in pure Quake", "hdr", "\t\treturn entnum > 0;", "\t\treturn 1;", 1),
    ("cross owns nothing", "edict", "\treturn fn >= pr_cross_first;\n}", "\treturn false;\n}", 1),
    ("touch never decides", "edict", "fn = ent->v.think ? ent->v.think : ent->v.touch;", "fn = ent->v.think;", 1),
    ("players are not Quake's in quake-player", "edict",
     "if (progs == pr_qplayer_image && num >= 1 && num <= svs.maxclients)\n\t\treturn true;", "", 1),
    ("no mask outside two images", "edict", "if (progs && (progs->crc == 5927 || PR_TwoImages ()))",
     "if (progs && PR_TwoImages ())", 1),
    ("free edicts masked", "edict", "if (ent->free || !(effects & QEX_EF_ALL) ||", "if (!(effects & QEX_EF_ALL) ||", 1),
    ("never given back", "edict", "\t\tent->v.effects = cleared ? (float) ((int) saved[i] & ~cleared) : saved[i];\n", "", 1),
    ("the cleared muzzle flash comes back", "edict",
     "ent->v.effects = cleared ? (float) ((int) saved[i] & ~cleared) : saved[i];",
     "ent->v.effects = saved[i];", 1),
    ("buffers never grow", "edict", "\t\tif (cap < sv.num_edicts)\n", "\t\tif (0)\n", 1),
    ("the client's mode ignored", "edict", "QuakeEffects_ClientLights (mode, i, svs.maxclients)", "1", 1),
    ("the rerelease test ignores the pent", "abi",
     "PR_QuakeHasGlobal (\"EF_QUADLIGHT\", QEX_EF_QUADLIGHT) &&\n\t\t(PR_QuakeHasGlobal (\"EF_PENTLIGHT\", QEX_EF_PENTALIGHT) ||\n\t\t PR_QuakeHasGlobal (\"EF_PENTALIGHT\", QEX_EF_PENTALIGHT));",
     "PR_QuakeHasGlobal (\"EF_QUADLIGHT\", QEX_EF_QUADLIGHT);", 1),
    ("only EF_PENTALIGHT spelled", "abi", "(PR_QuakeHasGlobal (\"EF_PENTLIGHT\", QEX_EF_PENTALIGHT) ||\n\t\t ",
     "(", 1),
    ("the global's value ignored", "abi", "== ev_float && G_FLOAT(d->ofs) == value;", "== ev_float;", 1),
    ("the global's type ignored", "abi", "return d && (d->type & ~DEF_SAVEGLOBAL) == ev_float &&", "return d &&", 1),
    ("the test survives a new progs", "edict", "\tpr_quake_qex_effects = false;\n", "", 1),
    ("client reads 16 as darklight", "cl", "if ((effects & EF_DARKLIGHT) && !nodlight)",
     "if ((ent->effects & EF_DARKLIGHT) && !nodlight)", 1),
    ("client reads 32 as darkfield", "cl", "if (effects & EF_DARKFIELD)", "if (ent->effects & EF_DARKFIELD)", 1),
    ("quad is red", "cl", "dl->color[0] = 0.25;\n\t\t\tdl->color[1] = 0.25;\n\t\t\tdl->color[2] = 1.0;",
     "dl->color[0] = 1.0;\n\t\t\tdl->color[1] = 0.25;\n\t\t\tdl->color[2] = 0.25;", 1),
    ("client lights every entity", "cl", "qexlights = QuakeEffects_ClientLights (FS_QuakeMode (), i, cl.maxclients) ?",
     "qexlights = 1 ?", 1),
    ("listen server sends unmasked", "frame", "HOST_CALLBACK (SV_SendClientMessagesQuake ());", "HOST_CALLBACK (SV_SendClientMessages ());", 1),
    ("dedicated server sends unmasked", "svhost", "=> SV_SendClientMessagesQuake(),", "=> SV_SendClientMessages(),", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    cc = os.environ.get("CC", "cc")
    srcs = {k: v.read_text() for k, v in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = [name for name, which, old, new, count in MUTANTS
                  if not check(cc, apply(srcs, which, old, new, count), td)]
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS the 2021 rerelease's quad and pent lights are Ironwail's (#1291): %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
