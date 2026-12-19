#!/usr/bin/env python3
"""r_showbboxes_links is Ironwail's bitmask: 1 outgoing, 2 incoming, 3 both (#1271).

It was a boolean, so 1 drew both directions and Ironwail's one-direction
values could not be expressed; it and r_showbboxes_targets also defaulted to
0 where Ironwail's are 3 and 1.

The decision lives in gl_rmain.c's ShowBBoxes_LinkFlags (with
ShowBBoxes_RefersTo and ShowBBoxes_StrMatch).  That block, from
`#define SHOWBBOX_LINK_OUTGOING` to the end of ShowBBoxes_LinkFlags, is lifted
out of the engine source verbatim, compiled against stubs for edict_t, the
field-def table and the string table, and run:

  focused.enemy = A                -> A is outgoing (mask 1, 3), nothing at 2
  B.goalentity = focused           -> B is incoming (mask 2, 3), nothing at 1
  C both ways                      -> 3 at mask 3, 1 at mask 1, 2 at mask 2
  focused.target == D.targetname   -> D outgoing; E.target == focused.targetname
                                      -> E incoming (Ironwail's target links)
  targets off (empty strings)      -> D and E unlinked
  focused.chain = F, F.chain = focused -> F unlinked (`chain` is QC's find list)
  a non-entity field holding the right bits -> unlinked
  an ev_entity field with DEF_SAVEGLOBAL set -> still counts
  mask 0                           -> nothing linked

The draw site is pinned: the cvar is masked with both bits before use, every
link goes through ShowBBoxes_LinkFlags, the three colours key off its flags,
and the defaults are 3 / 1 (tools/test_ironwail_inventory.py pins them against
Ironwail too).  Every check is then mutated and must fail.

    python3 tools/test_bbox_links.py
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GL_RMAIN = "engine/hexen2/gl_rmain.c"

PRELUDE = r"""
#include <stdio.h>
#include <string.h>
typedef int qboolean;
typedef int string_t;
#define true 1
#define false 0
#define DEF_SAVEGLOBAL (1 << 15)
enum { ev_void, ev_string, ev_float, ev_vector, ev_entity, ev_field };
typedef struct { unsigned short type, ofs; int s_name; } ddef_t;
typedef struct edict_s {
	int free;
	struct { string_t target, targetname; } v;
	int f[8];
} edict_t;

static edict_t edicts[16];
static const char *strings[] = { "", "chain", "enemy", "goalentity", "health",
	"door1", "gate", "lastthing", NULL };
static ddef_t defs[] = {
	{ ev_entity, 0, 1 },			/* chain */
	{ ev_entity, 1, 2 },			/* enemy */
	{ ev_entity | DEF_SAVEGLOBAL, 2, 3 },	/* goalentity */
	{ ev_float, 3, 4 },			/* health */
	{ ev_entity, 4, 7 },			/* lastthing */
};
static int ED_NumFieldDefs (void) { return (int)(sizeof(defs) / sizeof(defs[0])); }
static ddef_t *ED_FieldDefAt (int i) { return &defs[i]; }
static const char *PR_GetString (string_t s) { return strings[s]; }
#define E_INT(e,o) ((e)->f[o])
#define EDICT_TO_PROG(e) ((int)((e) - edicts) * 100)
"""

HARNESS = r"""
#define FOC (&edicts[1])
#define E(n) (&edicts[n])
static int fails;
static void want (const char *what, int got, int exp)
{
	if (got != exp) { printf ("%s: got %d, want %d\n", what, got, exp); fails++; }
}
static int flags (int n, int mask, const char *ft, const char *ftn)
{
	return ShowBBoxes_LinkFlags (E(n), FOC, mask, ft, ftn);
}
int main (void)
{
	int m;
	/* 2 = A, 3 = B, 4 = C, 5 = D, 6 = E, 7 = F, 8 = G */
	FOC->f[1] = EDICT_TO_PROG (E(2));		/* focused.enemy = A */
	E(3)->f[2] = EDICT_TO_PROG (FOC);		/* B.goalentity = focused */
	FOC->f[4] = EDICT_TO_PROG (E(4));		/* focused.lastthing = C */
	E(4)->f[1] = EDICT_TO_PROG (FOC);		/* C.enemy = focused */
	FOC->v.target = 5; E(5)->v.targetname = 5;	/* "door1" */
	FOC->v.targetname = 6; E(6)->v.target = 6;	/* "gate" */
	FOC->f[0] = EDICT_TO_PROG (E(7));		/* focused.chain = F */
	E(7)->f[0] = EDICT_TO_PROG (FOC);		/* F.chain = focused */
	E(8)->f[3] = EDICT_TO_PROG (FOC);		/* G.health holds the bits */

	for (m = 0; m <= 3; m++)
	{
		char what[64];
		int o = m & 1, i = m & 2;
		snprintf (what, sizeof(what), "A outgoing, mask %d", m);
		want (what, flags (2, m, "door1", "gate"), o);
		snprintf (what, sizeof(what), "B incoming, mask %d", m);
		want (what, flags (3, m, "door1", "gate"), i);
		snprintf (what, sizeof(what), "C both, mask %d", m);
		want (what, flags (4, m, "door1", "gate"), o | i);
		snprintf (what, sizeof(what), "D target match, mask %d", m);
		want (what, flags (5, m, "door1", "gate"), o);
		snprintf (what, sizeof(what), "E targetname match, mask %d", m);
		want (what, flags (6, m, "door1", "gate"), i);
		snprintf (what, sizeof(what), "D, targets off, mask %d", m);
		want (what, flags (5, m, "", ""), 0);
		snprintf (what, sizeof(what), "E, targets off, mask %d", m);
		want (what, flags (6, m, "", ""), 0);
		snprintf (what, sizeof(what), "F via chain, mask %d", m);
		want (what, flags (7, m, "door1", "gate"), 0);
		snprintf (what, sizeof(what), "G via a float field, mask %d", m);
		want (what, flags (8, m, "door1", "gate"), 0);
		snprintf (what, sizeof(what), "unrelated edict, mask %d", m);
		want (what, flags (9, m, "door1", "gate"), 0);
	}
	/* an empty targetname on both sides must not match an empty want */
	want ("empty strings never match", flags (9, 3, "", ""), 0);
	return fails != 0;
}
"""


def lift(src):
    a = src.find("#define SHOWBBOX_LINK_OUTGOING")
    m = re.search(r"static int ShowBBoxes_LinkFlags \([^)]*\)\s*\{", src[a:] if a >= 0 else "")
    if a < 0 or not m:
        return None
    i = a + m.end() - 1
    depth = 0
    for j in range(i, len(src)):
        depth += {"{": 1, "}": -1}.get(src[j], 0)
        if depth == 0:
            return src[a:j + 1]
    return None


def flat(t):
    return re.sub(r"\s+", " ", re.sub(r"/\*.*?\*/", " ", t, flags=re.S))


def pins(src):
    problems = []
    f = flat(src)
    for want, why in [
        ('{"r_showbboxes_links", "3", CVAR_NONE}', "r_showbboxes_links defaults to Ironwail's 3"),
        ('{"r_showbboxes_targets", "1", CVAR_NONE}', "r_showbboxes_targets defaults to Ironwail's 1"),
        ("links = r_showbboxes_links.integer & (SHOWBBOX_LINK_OUTGOING | SHOWBBOX_LINK_INCOMING);",
         "the draw site masks the cvar with both bits"),
        ("if (focused && links)", "the link block is gated on the masked bits"),
        ("flags = ShowBBoxes_LinkFlags (ed, focused, links, focus_target, focus_targetname);",
         "every link goes through ShowBBoxes_LinkFlags with the masked bits"),
        ("if (flags == (SHOWBBOX_LINK_OUTGOING | SHOWBBOX_LINK_INCOMING)) GL_ImmColor4f (0.4f, 1.0f, 1.0f, 0.85f);",
         "both directions draw cyan"),
        ("else if (flags == SHOWBBOX_LINK_OUTGOING) GL_ImmColor4f (0.4f, 1.0f, 0.4f, 0.85f);",
         "outgoing draws green"),
    ]:
        if flat(want) not in f:
            problems.append("pin lost: " + why)
    body = src[src.find("static void R_ShowBoundingBoxes (void)"):]
    body = body[:body.find("\n}\n")]
    if re.search(r"r_showbboxes_links\.integer\)", flat(body)):
        problems.append("r_showbboxes_links is read as a boolean in R_ShowBoundingBoxes")
    return problems


def run(cc, src, td):
    """None on pass, else the reason."""
    p = pins(src)
    if p:
        return "\n".join(p)
    code = lift(src)
    if code is None:
        return "could not lift SHOWBBOX_LINK_OUTGOING .. ShowBBoxes_LinkFlags from " + GL_RMAIN
    c = Path(td) / "links.c"
    exe = Path(td) / "links"
    c.write_text(PRELUDE + code + HARNESS)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build:\n" + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode:
        return r.stdout or "harness failed"
    return None


MUTANTS = [
    ("outgoing gated on the incoming bit",
     "if ((mask & SHOWBBOX_LINK_OUTGOING) &&", "if ((mask & SHOWBBOX_LINK_INCOMING) &&"),
    ("incoming gated on the outgoing bit",
     "if ((mask & SHOWBBOX_LINK_INCOMING) &&", "if ((mask & SHOWBBOX_LINK_OUTGOING) &&"),
    ("mask ignored (the old boolean)",
     "if ((mask & SHOWBBOX_LINK_OUTGOING) &&", "if ((mask) &&"),
    ("outgoing field refs read backwards",
     "(ShowBBoxes_RefersTo (focused, ed) ||", "(ShowBBoxes_RefersTo (ed, focused) ||"),
    ("incoming field refs read backwards",
     "(ShowBBoxes_RefersTo (ed, focused) ||", "(ShowBBoxes_RefersTo (focused, ed) ||"),
    ("target match dropped",
     "|| ShowBBoxes_StrMatch (focus_target, ed->v.targetname)", ""),
    ("targetname match dropped",
     "|| ShowBBoxes_StrMatch (focus_targetname, ed->v.target)", ""),
    ("target match on the wrong field",
     "ShowBBoxes_StrMatch (focus_target, ed->v.targetname)", "ShowBBoxes_StrMatch (focus_target, ed->v.target)"),
    ("empty strings match",
     "if (!*want)\n\t\treturn false;\n", ""),
    ("chain not skipped",
     '!strcmp (fname, "chain")', '!strcmp (fname, "nochain")'),
    ("non-entity fields counted",
     "(d->type & ~DEF_SAVEGLOBAL) != ev_entity)\n\t\t\tcontinue;\n\t\tfname = PR_GetString (d->s_name);\n\t\tif (!fname || !strcmp (fname, \"chain\"))",
     "0)\n\t\t\tcontinue;\n\t\tfname = PR_GetString (d->s_name);\n\t\tif (!fname || !strcmp (fname, \"chain\"))"),
    ("DEF_SAVEGLOBAL not masked off",
     "(d->type & ~DEF_SAVEGLOBAL) != ev_entity)\n\t\t\tcontinue;\n\t\tfname = PR_GetString (d->s_name);\n\t\tif (!fname || !strcmp (fname, \"chain\"))",
     "d->type != ev_entity)\n\t\t\tcontinue;\n\t\tfname = PR_GetString (d->s_name);\n\t\tif (!fname || !strcmp (fname, \"chain\"))"),
    ("links default back to 0",
     '{"r_showbboxes_links", "3", CVAR_NONE}', '{"r_showbboxes_links", "0", CVAR_NONE}'),
    ("targets default back to 0",
     '{"r_showbboxes_targets", "1", CVAR_NONE}', '{"r_showbboxes_targets", "0", CVAR_NONE}'),
    ("draw site reads the raw cvar",
     "flags = ShowBBoxes_LinkFlags (ed, focused, links,", "flags = ShowBBoxes_LinkFlags (ed, focused, r_showbboxes_links.integer,"),
    ("draw site gated on the boolean again",
     "if (focused && links)", "if (focused && r_showbboxes_links.integer)"),
    ("both-ways colour lost",
     "GL_ImmColor4f (0.4f, 1.0f, 1.0f, 0.85f);", "GL_ImmColor4f (0.4f, 1.0f, 0.4f, 0.85f);"),
]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    src = (ROOT / GL_RMAIN).read_text()
    with tempfile.TemporaryDirectory() as td:
        err = run(cc, src, td)
        if err:
            sys.exit("FAIL: r_showbboxes_links bitmask (#1271):\n" + err)
        blind = []
        for name, old, new in MUTANTS:
            if src.count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times, want 1" % (name, src.count(old)))
            err = run(cc, src.replace(old, new), td)
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS r_showbboxes_links is Ironwail's outgoing/incoming bitmask, defaults 3 / 1 (#1271): "
          "%d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
