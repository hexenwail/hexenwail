#!/usr/bin/env python3
"""pimpmodel() on a model name nothing precached returns 0 and leaves the
model table alone (GitHub #801).

The client's PF_pimpmodel looked the entity's model up with Mod_FindName and
tested the result for NULL.  Mod_FindName never returns NULL: for a name it
does not know it allocates a mod_known slot, marks it NL_NEEDS_LOADED and
hands it back.  So `e.model = "<never precached>"; pimpmodel(e, ...)`

  - took a mod_known slot that nothing would ever load,
  - returned 1 and set the per-entity override active,
  - OR-ed EF_SPIN / EF_FLOAT and the QC flags into that empty entry,

and enough distinct names reached Sys_Error("mod_numknown == MAX_MOD_KNOWN"):
a cosmetic builtin killing the client, as in #798.

This lifts, verbatim, the client PF_pimpmodel out of engine/h2shared/pr_cmds.c
and Mod_FindExisting + Mod_FindName out of both model tables, gl_model.c
(desktop GL and GLES) and model.c (the WEBSOFT software renderer).  It builds
one program per table against stubs for the hash and the cache, precaches a
few names through the real Mod_FindName, and requires:

  - a precached, loaded model still pimps: returns 1, spin reaches the model;
  - a known model whose data is not loaded (NL_NEEDS_LOADED, as Mod_ClearAll
    leaves a flushed alias model) still pimps, exactly as before;
  - an unknown name returns 0, leaves the override inactive, and changes no
    byte of mod_known and not mod_numknown;
  - a name still in mod_known from an earlier map, but not precached on this
    one, returns 0 too, as h2ded answers for it;
  - twice MAX_MOD_KNOWN distinct unknown names never reach Sys_Error;
  - Mod_FindExisting answers the same entry as Mod_FindName for every known
    name, NULL for "" and for an unknown name, and allocates nothing.

Arguments, both optional, for showing the test fails without the fix:
  --pr-cmds PATH     another pr_cmds.c
  --model-dir DIR    a directory holding another gl_model.c and model.c
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_modelpimp_spawnflags as pimp  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
H2SHARED = ROOT / "engine/h2shared"

STUBS = r'''
#include <assert.h>
#include <setjmp.h>
#define MAX_QPATH 64
#define NL_PRESENT 0
#define NL_NEEDS_LOADED 1
#define NL_UNREFERENCED 2
typedef enum { mod_brush, mod_sprite, mod_alias } modtype_t;
typedef struct { void *data; } cache_user_t;
typedef struct qmodel_s {
	char name[MAX_QPATH];
	int needload;
	qboolean is_placeholder;
	modtype_t type;
	cache_user_t cache;
	int flags, orig_flags, ex_flags;
	float glow_settings[GLOW_SETTINGS_COUNT];
} qmodel_t;

static qmodel_t mod_known[MAX_MOD_KNOWN];
static int mod_numknown;

/* One bucket is enough: the lookups walk it and compare names themselves. */
typedef struct { int first, next[MAX_MOD_KNOWN]; } hashtab_t;
static hashtab_t hash_mod = { -1 };
static int Hash_GenerateKeyString (hashtab_t *h, const char *s, qboolean c)
{ (void)h; (void)s; (void)c; return 0; }
static int Hash_First (hashtab_t *h, int key) { (void)key; return h->first; }
static int Hash_Next (hashtab_t *h, int i) { return h->next[i]; }
static void Hash_Add (hashtab_t *h, int key, int i)
{ (void)key; h->next[i] = h->first; h->first = i; }
static void *Cache_Check (cache_user_t *c) { return c->data; }
static void Cache_Free (cache_user_t *c) { c->data = NULL; }
static void q_strlcpy (char *d, const char *s, size_t n) { snprintf (d, n, "%s", s); }

static jmp_buf sys_error;
static void Sys_Error (const char *f, ...) { (void)f; longjmp (sys_error, 1); }

typedef struct {
	struct {
		int model;
		float flags, abslight, health, max_health, spawnflags;
		vec3_t view_ofs, origin;
	} v;
} edict_t;
static edict_t the_edict;
static vec3_t the_colour;
static pimp_override_t the_pimp;
#define OFS_PARM0 0
#define OFS_PARM1 1
#define OFS_RETURN 2
#define G_EDICT(o) (&the_edict)
#define G_VECTOR(o) (the_colour)
#define NUM_FOR_EDICT(e) 1

/* What this map precached: index 0 is the server's "" placeholder, 1 the
 * map.  models/oldmap.mdl is in mod_known but not here. */
#define MAX_MODELS 16
static struct { const char *model_precache[MAX_MODELS]; } sv = { {
	"", "maps/test.bsp", "models/loaded.mdl", "models/flushed.mdl",
	"models/other.mdl" } };

/* .model is an index into this; 0 is the progs' "" at offset 0. */
static char strings[8][MAX_QPATH] = { "" };
static const char *PR_GetString (int s) { return strings[s]; }
static void Con_Printf (const char *f, ...) { (void)f; }
static void Con_DPrintf (const char *f, ...) { (void)f; }
static pimp_override_t *R_GetPimpOverride (int n) { (void)n; return &the_pimp; }
static void R_AddPimpSelfOnly (int n) { (void)n; }
static void Mod_ReuploadAliasSkins (qmodel_t *m) { (void)m; }
static const char *ED_GetProperty (edict_t *e, const char *k) { (void)e; (void)k; return "0"; }
'''

MAIN = r'''
static qmodel_t before[MAX_MOD_KNOWN];
static int before_num;

static void snap (void)
{
	memcpy (before, mod_known, sizeof(mod_known));
	before_num = mod_numknown;
}

static int untouched (void)
{
	return before_num == mod_numknown
		&& !memcmp (before, mod_known, sizeof(mod_known));
}

/* Returns -1 for a Sys_Error. */
static int pimp_call (const char *name, int spawnflags)
{
	snprintf (strings[1], MAX_QPATH, "%s", name);
	memset (&the_pimp, 0, sizeof(the_pimp));
	memset (&the_edict, 0, sizeof(the_edict));
	the_edict.v.model = 1;
	the_edict.v.spawnflags = spawnflags;
	the_edict.v.flags = 4096;	/* EF_TRANSPARENT, a QC flags bit */
	result.f = -1;
	if (setjmp (sys_error))
		return -1;
	PF_pimpmodel ();
	assert (result.f == 0 || result.f == 1);
	return (int)result.f;
}

static qmodel_t *precache (const char *name, int needload, int flags)
{
	qmodel_t *m = Mod_FindName (name);
	m->needload = needload;
	m->type = mod_alias;
	m->flags = m->orig_flags = flags;
	return m;
}

int main (void)
{
	qmodel_t *loaded, *flushed;
	char name[MAX_QPATH];
	int i, ret, died, nonzero, numknown;

	loaded = precache ("models/loaded.mdl", NL_PRESENT, EF_ROTATE);
	/* -dedicated has the server's list, but no renderer models. */
	isDedicated = true;
	snap ();
	ret = pimp_call ("models/flushed.mdl", PIMP_SF_SPIN);
	printf ("dedicated|%d|%d|%d|", ret, the_pimp.active, untouched ());
	printf ("%d\n", pimp_call ("models/unknown.mdl", PIMP_SF_SPIN));
	isDedicated = false;

	flushed = precache ("models/flushed.mdl", NL_NEEDS_LOADED, EF_ROTATE);
	precache ("models/other.mdl", NL_PRESENT, 0);
	precache ("models/oldmap.mdl", NL_PRESENT, 0);

	ret = pimp_call ("models/loaded.mdl", PIMP_SF_SPIN);
	printf ("loaded|%d|%d|%d\n", ret, the_pimp.active,
		(loaded->ex_flags & EF_SPIN) && the_pimp.model == loaded);

	ret = pimp_call ("models/flushed.mdl", PIMP_SF_FLOAT);
	printf ("flushed|%d|%d|%d\n", ret, the_pimp.active,
		(flushed->ex_flags & EF_FLOAT) && the_pimp.model == flushed);

	snap ();
	ret = pimp_call ("models/never_precached.mdl",
			 PIMP_SF_SPIN | PIMP_SF_FLOAT | PIMP_SF_GLOW);
	printf ("unknown|%d|%d|%d|%d\n", ret, the_pimp.active, untouched (),
		mod_numknown - before_num);

	snap ();
	ret = pimp_call ("models/oldmap.mdl", PIMP_SF_SPIN);
	printf ("stale|%d|%d|%d\n", ret, the_pimp.active, untouched ());

	snap ();
	died = nonzero = 0;
	for (i = 0; i < 2 * MAX_MOD_KNOWN; i++)
	{
		snprintf (name, sizeof(name), "models/unknown%d.mdl", i);
		ret = pimp_call (name, PIMP_SF_SPIN);
		if (ret < 0)
		{
			died = 1;
			break;
		}
		if (ret != 0)
			nonzero++;
	}
	printf ("flood|%d|%d|%d|%d\n", died, nonzero, untouched (), i);

	numknown = mod_numknown;
	printf ("parity|%d|%d|%d|%d|%d\n",
		Mod_FindExisting ("models/loaded.mdl") == Mod_FindName ("models/loaded.mdl"),
		Mod_FindExisting ("models/flushed.mdl") == Mod_FindName ("models/flushed.mdl"),
		Mod_FindExisting ("models/nowhere.mdl") == NULL,
		Mod_FindExisting ("") == NULL,
		mod_numknown == numknown);
	return 0;
}
'''

WANT = {
    "dedicated": "1|0|1|0",
    "loaded": "1|1|1",
    "flushed": "1|1|1",
    "unknown": "0|0|1|0",
    "stale": "0|0|1",
    "parity": "1|1|1|1|1",
}
WHY = {
    "dedicated": "a headless server must accept only precached names without "
                 "creating renderer state",
    "loaded": "a precached, loaded model must still pimp (return, active, "
              "spin on the model)",
    "flushed": "a known model with its data unloaded must still pimp, as "
               "before #801 (return, active, float on the model)",
    "unknown": "an unknown name must return 0, stay inactive and leave "
               "mod_known as it was (return, active, untouched, slots added)",
    "stale": "a name in mod_known from an earlier map but not precached on "
             "this one must return 0, as on h2ded (return, active, untouched)",
    "parity": "Mod_FindExisting must agree with Mod_FindName on known names "
              "and answer NULL for unknown and \"\", allocating nothing",
}


def fail(msg):
    sys.exit("FAIL: " + msg)


def lift_function(text, sig, where):
    a = text.find(sig)
    if a < 0:
        return None
    b = text.find("\n}\n", a)
    if b < 0:
        fail("no end to %r in %s" % (sig, where))
    return text[a:b + 3]


def lift_client_pimpmodel(src):
    text = src.read_text()
    func = lift_function(text, "static void PF_pimpmodel (void)\n{", src)
    if not func:
        fail("PF_pimpmodel not found in %s" % src)
    return func


def lift_table(src):
    text = src.read_text()
    m = re.search(r"^#define\s+MAX_MOD_KNOWN\s+(\d+)", text, re.M)
    if not m:
        fail("MAX_MOD_KNOWN not defined in %s" % src)
    # The production table size still comes from the loader. The two C
    # variants now supply the oracle for check-rust-cl-entities.sh.
    if src.parent == H2SHARED:
        text = (ROOT / "engine/rust/cl_entities/tests" / src.name).read_text()
    existing = lift_function(
        text, "qmodel_t *Mod_FindExisting (const char *name)\n{", src)
    findname = lift_function(
        text, "qmodel_t *Mod_FindName (const char *name)\n{", src)
    if not findname:
        fail("Mod_FindName not found in %s" % src)
    if not existing:
        # Built anyway, so an old pr_cmds.c can be shown failing; the parity
        # row then fails on its own.
        existing = ("qmodel_t *Mod_FindExisting (const char *name)\n"
                    "{ (void)name; return (qmodel_t *)-1; }\n")
    return int(m.group(1)), existing, findname


def run_table(table, pr_cmds, cc):
    max_known, existing, findname = lift_table(table)
    sf_defs, _ = pimp.lift(pr_cmds)
    program = "\n".join([
        pimp.PRELUDE, "#define MAX_MOD_KNOWN %d" % max_known,
        pimp.constants(), pimp.override_struct(), STUBS,
        "qmodel_t *Mod_FindExisting (const char *name);",
        existing, findname, sf_defs, pimp.precache_helper(pr_cmds),
        lift_client_pimpmodel(pr_cmds), MAIN])

    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "pimpunknown.c"
        exe = Path(work) / "pimpunknown"
        c.write_text(program)
        r = subprocess.run([cc, "-std=gnu99", "-w", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the lifted functions from %s and %s no longer compile "
                 "against the stubs:\n%s" % (table, pr_cmds, r.stderr[-3000:]))
        out = subprocess.run([str(exe)], check=True, capture_output=True,
                             text=True).stdout.splitlines()
    return max_known, dict(line.split("|", 1) for line in out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pr-cmds", type=Path, default=pimp.PR_CMDS)
    ap.add_argument("--model-dir", type=Path, default=H2SHARED)
    args = ap.parse_args()
    cc = os.environ.get("CC", "cc")

    errors = []
    for name in ("gl_model.c", "model.c"):
        max_known, got = run_table(args.model_dir / name, args.pr_cmds, cc)
        for row, want in WANT.items():
            have = got.get(row)
            ok = have == want
            print("[%-10s] %-8s %-12s want %-12s %s"
                  % (name, row, have, want, "ok" if ok else "FAIL"))
            if not ok:
                errors.append("%s, %s: %s" % (name, row, WHY[row]))

        died, nonzero, untouched, calls = got.get("flood", "?|?|?|?").split("|")
        ok = died == "0" and nonzero == "0" and untouched == "1"
        print("[%-10s] flood    %d unknown names: Sys_Error %s, nonzero "
              "returns %s, table untouched %s  %s"
              % (name, 2 * max_known, died, nonzero, untouched,
                 "ok" if ok else "FAIL"))
        if not ok:
            errors.append("%s, flood: %s distinct unknown names %s"
                          % (name, calls,
                             "reached Sys_Error(\"mod_numknown == "
                             "MAX_MOD_KNOWN\")" if died == "1" else
                             "returned nonzero or grew mod_known"))

    for e in errors:
        print("FAIL: " + e)
    if errors:
        sys.exit(1)
    print("PASS (gl_model.c and model.c)")


if __name__ == "__main__":
    main()
