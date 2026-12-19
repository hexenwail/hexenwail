#!/usr/bin/env python3
"""misc_modelpimp's spawnflags decide its effects, and nothing else does
(GitHub #277).

Field report: a misc_modelpimp "produced the glow on the model even though the
spawnflag (4) for the glow is off; at the same time it ignores the spin
spawnflag (1)".  Both halves had one cause each in PF_pimpmodel:

  - glow without 4: a colour on a controller with neither 4 nor 8 (and no
    r15 reach bit) turned the orb on by inference, and wrote it through to
    the shared model;
  - no spin with 1: EF_SPIN stayed on the controller's own override, and the
    controller is EF_NODRAW, never sent to the client, so nothing that is
    drawn ever carried it.

Inky's original PimpModel (the reference: Shanjaq/uhexen2, "New function
PimpModel to decorate models with cool client-side effects previously hard
coded for certain models only") wrote every bit to the target model, and gave
the orb for bit 4 only.  Shipped Storm over Thyrion content is shaped for that:
33 of its spawnflags-1 controllers are puzzle keys meant to turn, carrying a
colour that never drew an orb there.

This lifts PF_pimpmodel out of engine/h2shared/pr_cmds.c verbatim, compiles it
against stubs, and calls it for every spawnflags value 0..255, with and
without a glow_color, on a plain model and on one with a built-in glow
(XF_GLOW, the mana models).  For each it reads what a drawn sibling sharing the
model gets (the model's ex_flags, which R_GetPimpFlags ORs in) and what the
controller's own override holds, and requires:

  - an orb (EF_GLOW, shared or self-only) exactly when bit 4 is set;
  - EF_SPIN on the drawn model exactly when bit 1 is set, EF_FLOAT exactly
    when bit 2 is;
  - a model's built-in glow left as it was (the pimp is additive);
  - cubemap chrome (XF_ENVMAP, #31) on the controller exactly when bit 128
    is set, and shared to the drawn model exactly when 128 is set without
    16, the reach rule glow and cast light follow.

An optional argument names another pr_cmds.c, for showing the test fails
without the fix.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PR_CMDS = ROOT / "engine/h2shared/pr_cmds.c"
GL_MODEL = ROOT / "engine/h2shared/gl_model.h"

CONSTANTS = ["EF_SPIN", "EF_FLOAT", "EF_GLOW", "EF_ILLUMINATE", "XF_GLOW",
             "XF_NO_DLIGHT", "XF_ENVMAP", "EF_ROCKET", "EF_GRENADE", "EF_GIB", "EF_ROTATE",
             "EF_TRACER", "EF_ZOMGIB", "EF_TRACER2", "EF_TRACER3",
             "EF_FIREBALL", "EF_ICE", "EF_MIP_MAP", "EF_SPIT",
             "EF_TRANSPARENT", "EF_SPELL", "EF_HOLEY", "EF_SPECIAL_TRANS",
             "EF_FACE_VIEW", "EF_VORP_MISSILE", "EF_SET_STAFF",
             "EF_MAGICMISSILE", "EF_BONESHARD", "EF_SCARAB", "EF_ACIDBALL",
             "EF_BLOODSHOT", "EF_MIP_MAP_FAR", "GLOW_SETTINGS_COUNT",
             "COLOR_R", "COLOR_G", "COLOR_B", "COLOR_A", "ORB_OFFSET_X",
             "ORB_OFFSET_Y", "ORB_OFFSET_Z", "ORB_RADIUS", "LIGHT_STYLE",
             "LIGHT_RADIUS"]

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef float vec3_t[3];
typedef int qboolean;
static qboolean isDedicated;
#define true 1
#define false 0
#define VectorCopy(a,b) ((b)[0]=(a)[0],(b)[1]=(a)[1],(b)[2]=(a)[2])
#define __thisfunc__ "PF_pimpmodel"
/* HexenC compares the result as a float, not just as nonzero bits. */
static union { float f; int i; } result;
#define G_FLOAT(o) (result.f)
#define G_INT(o) (result.i)
'''

STUBS = r'''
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
static qmodel_t the_model;
static pimp_override_t the_pimp;
static int self_only_registered;
#define OFS_PARM0 0
#define OFS_PARM1 1
#define OFS_RETURN 2
#define G_EDICT(o) (&the_edict)
#define G_VECTOR(o) (the_colour)
#define NUM_FOR_EDICT(e) 1
static const char *PR_GetString (int s) { (void)s; return "models/test.mdl"; }
#define MAX_MODELS 8
static struct { const char *model_precache[MAX_MODELS]; } sv =
	{ { "", "maps/test.bsp", "models/test.mdl" } };
static qmodel_t *Mod_FindExisting (const char *n) { (void)n; return &the_model; }
static void Con_DPrintf (const char *f, ...) { (void)f; }
static pimp_override_t *R_GetPimpOverride (int n) { (void)n; return &the_pimp; }
static void R_AddPimpSelfOnly (int n) { (void)n; self_only_registered = 1; }
static void Mod_ReuploadAliasSkins (qmodel_t *m) { (void)m; }
static const char *ED_GetProperty (edict_t *e, const char *k) { (void)e; (void)k; return "0"; }
'''

MAIN = r'''
int main (void)
{
	int sf, col, builtin;
	for (builtin = 0; builtin < 2; builtin++)
	for (col = 0; col < 2; col++)
	for (sf = 0; sf < 256; sf++)
	{
		memset (&the_model, 0, sizeof(the_model));
		memset (&the_pimp, 0, sizeof(the_pimp));
		memset (&the_edict, 0, sizeof(the_edict));
		if (builtin)
			the_model.ex_flags = XF_GLOW;
		the_edict.v.model = 1;
		the_edict.v.spawnflags = sf;
		the_edict.v.health = 10;
		the_colour[0] = the_colour[1] = the_colour[2] = col ? 255 : 0;
		self_only_registered = 0;
		result.f = -1;
		PF_pimpmodel ();
		printf ("%d %d %d %d %d %d %d %d\n", builtin, col, sf, result.f == 1,
			the_model.ex_flags, the_pimp.ex_flags, the_pimp.self_orb,
			self_only_registered);
	}
	return 0;
}
'''


def fail(msg):
    sys.exit("FAIL: " + msg)


def constants():
    text = GL_MODEL.read_text()
    out = []
    for name in CONSTANTS:
        m = re.search(r"#define\s+%s\s+(.+?)(?:/\*|//|$)" % name, text, re.M)
        if not m:
            fail("%s not defined in %s" % (name, GL_MODEL))
        out.append("#define %s %s" % (name, m.group(1).strip()))
    return "\n".join(out)


def override_struct():
    text = GL_MODEL.read_text()
    b = text.find("} pimp_override_t;")
    a = text.rfind("typedef struct", 0, b)
    if a < 0 or b < 0:
        fail("pimp_override_t not found in %s" % GL_MODEL)
    return text[a:b + len("} pimp_override_t;")]


def precache_helper(src):
    """PF_PimpModelPrecached, which both PF_pimpmodel bodies call (#801).
    Callers stub `sv.model_precache` and MAX_MODELS."""
    text = Path(src).read_text()
    sig = "static qboolean PF_PimpModelPrecached (const char *name)\n{"
    a = text.find(sig)
    if a < 0:
        return ""	# an older pr_cmds.c, from before the helper
    b = text.find("\n}\n", a)
    return text[a:b + 3]


def lift(src):
    text = src.read_text()
    sf = "\n".join(re.findall(r"^#define\s+PIMP_SF_\w+.*$", text, re.M))
    if "PIMP_SF_GLOW" not in sf:
        fail("PIMP_SF_* bits not found in %s" % src)
    sig = "static void PF_pimpmodel (void)\n{"
    a = text.find(sig)
    if a < 0:
        fail("cannot find %r in %s" % (sig, src))
    b = text.find("\n}\n", a)
    return sf, text[a:b + 3]


def main():
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else PR_CMDS
    sf_defs, func = lift(src)
    program = "\n".join([PRELUDE, constants(), override_struct(), STUBS,
                         sf_defs, precache_helper(src), func, MAIN])

    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "pimpflags.c"
        exe = Path(work) / "pimpflags"
        c.write_text(program)
        r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-w",
                            "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the lifted PF_pimpmodel no longer compiles against the "
                 "stubs:\n" + r.stderr[-3000:])
        out = subprocess.run([str(exe)], check=True, capture_output=True,
                             text=True).stdout.split("\n")

    consts = dict(re.findall(r"#define (\w+) (.+)", constants()))
    bit = {k: eval(v) for k, v in consts.items()
           if k.startswith(("EF_", "XF_"))}

    errors = []
    table = {}
    for line in out:
        if not line.strip():
            continue
        builtin, col, sf, ret, mod_ex, pimp_ex, self_orb, reg = map(int, line.split())
        if ret != 1:
            errors.append("sf=%d col=%d: pimpmodel returned %d" % (sf, col, ret))
            continue
        orb = bool(mod_ex & bit["EF_GLOW"]) or bool(self_orb)
        spin = bool(mod_ex & bit["EF_SPIN"])
        flt = bool(mod_ex & bit["EF_FLOAT"])
        want_orb = bool(sf & 4)
        tag = "sf=%-3d colour=%s builtin_glow=%d" % (sf, "yes" if col else "no ", builtin)
        if orb != want_orb:
            errors.append("%s: orb %s, want %s" % (tag, orb, want_orb))
        if bool(pimp_ex & bit["EF_GLOW"]) != want_orb:
            errors.append("%s: controller EF_GLOW %s, want %s"
                          % (tag, bool(pimp_ex & bit["EF_GLOW"]), want_orb))
        if spin != bool(sf & 1):
            errors.append("%s: drawn model spins %s, want %s" % (tag, spin, bool(sf & 1)))
        if flt != bool(sf & 2):
            errors.append("%s: drawn model floats %s, want %s" % (tag, flt, bool(sf & 2)))
        if builtin and not (mod_ex & bit["XF_GLOW"]):
            errors.append("%s: built-in XF_GLOW stripped" % tag)
        env_ctl = bool(pimp_ex & bit["XF_ENVMAP"])
        env_shared = bool(mod_ex & bit["XF_ENVMAP"])
        if env_ctl != bool(sf & 128):
            errors.append("%s: controller XF_ENVMAP %s, want %s" % (tag, env_ctl, bool(sf & 128)))
        want_shared = bool(sf & 128) and not (sf & 16)
        if env_shared != want_shared:
            errors.append("%s: drawn model XF_ENVMAP %s, want %s" % (tag, env_shared, want_shared))
        table[(builtin, col, sf)] = (orb, spin, flt)

    print("sf  colour | orb  spin float  (drawn sibling of a plain model)")
    for sf in (0, 1, 2, 4, 5, 8, 12, 13, 16, 17, 20, 29, 32, 33):
        for col in (0, 1):
            if (0, col, sf) in table:
                o, s, f = table[(0, col, sf)]
                print("%-3d %-6s | %-4s %-4s %s" % (sf, "yes" if col else "no", o, s, f))

    # A few of each kind, so one kind cannot hide another.
    kinds = {}
    for e in errors:
        kinds.setdefault(e.split(": ", 1)[1].split(" ")[0:3][-1], []).append(e)
    for kind, errs in kinds.items():
        for e in errs[:6]:
            print("FAIL: " + e)
        if len(errs) > 6:
            print("FAIL: ... and %d more like it" % (len(errs) - 6))
    if errors:
        sys.exit(1)
    print("PASS (%d cases)" % len(table))


if __name__ == "__main__":
    main()
