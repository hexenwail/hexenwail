#!/usr/bin/env python3
"""pimpmodel() on an entity whose model is "" fails quietly, on the client
and on h2ded alike (GitHub #798).

The client's PF_pimpmodel only tested the model's string offset for 0.  An
empty name reaches an entity at a nonzero offset in two ordinary ways:

  - setmodel(e, "") matches sv.model_precache[0], the engine's own static
    "", and PR_SetEngineString() gives that a negative known-string offset;
  - a progs built by Raven's hcc or by jsHexen2-hcc gives a "" literal its
    own nonzero offset, so `e.model = ""` does too.

Either way the guard passed and Mod_FindName("") ran, which is
Sys_Error("NULL name"): a cosmetic builtin killed the client.  h2ded's
PF_pimpmodel answered 1 for the same entity, so the QC saw different values
depending on which build ran it.

This lifts both PF_pimpmodel bodies out of engine/h2shared/pr_cmds.c
verbatim (the client one, then the SERVERONLY one), compiles them against
stubs whose Mod_FindName("") does what the real one does -- never returns --
and calls each with the model at offset 0, at a nonzero "" offset, at a
negative known-string "" offset, and at a real model name.  It requires:

  - every empty name returns 0, never reaches Mod_FindName, prints nothing
    and leaves the per-entity override inactive;
  - a real model name still returns 1 on both sides;
  - a name the map never precached returns 0 on both sides, reaches no
    model lookup and leaves the override inactive (#801);
  - the client and h2ded return the same value for every case.

An optional argument names another pr_cmds.c, for showing the test fails
without the fix.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_modelpimp_spawnflags as pimp  # noqa: E402

SIG = "static void PF_pimpmodel (void)\n{"

STUBS = r'''
#include <setjmp.h>
typedef struct qmodel_s {
	int flags, orig_flags, ex_flags;
	float glow_settings[GLOW_SETTINGS_COUNT];
} qmodel_t;
typedef struct {
	struct {
		int model;
		float flags, abslight, health, max_health, spawnflags;
		vec3_t view_ofs, origin;
	} v;
} edict_t;
static edict_t the_edict;
static vec3_t the_colour;
static int the_return;
static qmodel_t the_model;
static pimp_override_t the_pimp;
static int findname_calls, prints;
static jmp_buf sys_error;
#define OFS_PARM0 0
#define OFS_PARM1 1
#define OFS_RETURN 2
#define G_EDICT(o) (&the_edict)
#define G_VECTOR(o) (the_colour)
#define G_INT(o) (the_return)
#define NUM_FOR_EDICT(e) 1

/* pr_strings[0] is "" by progs convention; offset 7 stands for a compiled ""
 * literal elsewhere in the string table; -1 is the engine's known string for
 * sv.model_precache[0], the static "" that setmodel(e, "") hands back. */
static const char pr_strings[] = "\0models\0\0models/test.mdl\0models/unknown.mdl";
/* What the server precached: index 0 is its "" placeholder, 1 the map. */
#define MAX_MODELS 8
static struct { const char *model_precache[MAX_MODELS]; } sv =
	{ { "", "maps/test.bsp", "models/test.mdl" } };
static const char *const known[] = { "" };
static const char *PR_GetString (int s)
{
	if (s < 0)
		return known[-1 - s];
	return pr_strings + s;
}
static qmodel_t *Mod_FindName (const char *n)
{
	findname_calls++;
	if (!n[0])
		longjmp (sys_error, 1);	/* gl_model.c: Sys_Error ("NULL name") */
	return &the_model;
}
/* PF_pimpmodel looks the name up here since #801.  The real one answers
 * NULL for "" rather than dying, which would hide a missing guard, so this
 * one dies like Mod_FindName to keep the guard pinned. */
static qmodel_t *Mod_FindExisting (const char *n)
{
	findname_calls++;
	if (!n[0])
		longjmp (sys_error, 1);
	return &the_model;
}
static void Con_Printf (const char *f, ...) { (void)f; prints++; }
static void Con_DPrintf (const char *f, ...) { (void)f; }	/* developer only */
static pimp_override_t *R_GetPimpOverride (int n) { (void)n; return &the_pimp; }
static void R_AddPimpSelfOnly (int n) { (void)n; }
static void Mod_ReuploadAliasSkins (qmodel_t *m) { (void)m; }
static const char *ED_GetProperty (edict_t *e, const char *k) { (void)e; (void)k; return "0"; }
'''

MAIN = r'''
static const struct { int ofs; const char *what; } cases[] = {
	{ 0,  "offset 0" },
	{ 7,  "\"\" literal at a nonzero offset" },
	{ -1, "setmodel(e, \"\") known string" },
	{ 9,  "models/test.mdl" },
	{ 25, "models/unknown.mdl (not precached)" },
};

static void run (void (*fn) (void), const char *side, int i)
{
	memset (&the_model, 0, sizeof(the_model));
	memset (&the_pimp, 0, sizeof(the_pimp));
	memset (&the_edict, 0, sizeof(the_edict));
	the_edict.v.model = cases[i].ofs;
	the_edict.v.spawnflags = 4;
	the_edict.v.health = 10;
	the_colour[0] = the_colour[1] = the_colour[2] = 255;
	findname_calls = prints = 0;
	the_return = -1;
	if (setjmp (sys_error))
	{
		printf ("%s|%s|SYS_ERROR|%d|%d|%d\n", side, cases[i].what,
			findname_calls, prints, the_pimp.active);
		return;
	}
	fn ();
	printf ("%s|%s|%d|%d|%d|%d\n", side, cases[i].what, the_return,
		findname_calls, prints, the_pimp.active);
}

int main (void)
{
	int i;
	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++)
	{
		run (PF_pimpmodel_client, "client", i);
		run (PF_pimpmodel_h2ded, "h2ded", i);
	}
	return 0;
}
'''

REAL = "models/test.mdl"


def fail(msg):
    sys.exit("FAIL: " + msg)


def lift_both(src):
    text = src.read_text()
    bodies = []
    at = 0
    while True:
        a = text.find(SIG, at)
        if a < 0:
            break
        b = text.find("\n}\n", a)
        bodies.append(text[a:b + 3])
        at = b
    if len(bodies) != 2:
        fail("expected 2 PF_pimpmodel bodies (client, h2ded) in %s, found %d"
             % (src, len(bodies)))
    client = bodies[0].replace("PF_pimpmodel", "PF_pimpmodel_client", 1)
    h2ded = bodies[1].replace("PF_pimpmodel", "PF_pimpmodel_h2ded", 1)
    return client, h2ded


def main():
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else pimp.PR_CMDS
    sf_defs, _ = pimp.lift(src)
    client, h2ded = lift_both(src)
    program = "\n".join([pimp.PRELUDE, pimp.constants(), pimp.override_struct(),
                         STUBS, sf_defs, pimp.precache_helper(src), client,
                         h2ded, MAIN])

    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "pimpempty.c"
        exe = Path(work) / "pimpempty"
        c.write_text(program)
        r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-w",
                            "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the lifted PF_pimpmodel bodies no longer compile against "
                 "the stubs:\n" + r.stderr[-3000:])
        out = subprocess.run([str(exe)], check=True, capture_output=True,
                             text=True).stdout.splitlines()

    errors = []
    results = {}
    print("%-7s %-34s %-9s %-9s %-6s %s" % ("side", "model", "returns",
                                            "findname", "prints", "active"))
    for line in out:
        side, what, ret, calls, prints, active = line.split("|")
        print("%-7s %-34s %-9s %-9s %-6s %s" % (side, what, ret, calls,
                                                prints, active))
        results[(side, what)] = ret
        tag = "%s, %s" % (side, what)
        if ret == "SYS_ERROR":
            errors.append("%s: Mod_FindName(\"\") reached, Sys_Error kills "
                          "the client" % tag)
            continue
        if what == REAL:
            if ret != "1":
                errors.append("%s: returned %s, want 1" % (tag, ret))
            continue
        if ret != "0":
            errors.append("%s: returned %s, want 0" % (tag, ret))
        if calls != "0":
            errors.append("%s: model lookup called %s times" % (tag, calls))
        if prints != "0":
            errors.append("%s: printed %s console lines" % (tag, prints))
        if active != "0":
            errors.append("%s: per-entity override left active" % tag)

    whats = sorted({w for _, w in results})
    for w in whats:
        a, b = results.get(("client", w)), results.get(("h2ded", w))
        if a != b:
            errors.append("%s: client returns %s, h2ded returns %s" % (w, a, b))

    for e in errors:
        print("FAIL: " + e)
    if errors:
        sys.exit(1)
    print("PASS (%d cases, client and h2ded)" % len(results))


if __name__ == "__main__":
    main()
