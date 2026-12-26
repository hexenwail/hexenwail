#!/usr/bin/env python3
"""HexenWorld prediction carries the pmove state hwsv keeps between commands
(GitHub #652, item 2).

hwsv's SV_RunCmd never clears pmove, so two of its fields live on from one
command to the next, and the client's HWCL_PredStepPmove memset both to 0:

  * waterjumptime: CheckWaterJump sets it to 2 and, until the player lands
    or starts to fall, PlayerMove skips friction and acceleration, keeps the
    jump's velocity through walls and does not re-check the jump.  The
    client re-ran CheckWaterJump on every replayed command, relaunching the
    jump each time.  And on hwsv the global pmove carried one player's water
    jump into the next player's command.
  * teleport_time: SV_RunCmd passes the player's .teleport_time, and while
    it is ahead PM_AirMove ignores the move keys (after a teleporter, a water
    jump, a freeze).  The client predicted walking through all of it.

Now hwcl_pred_state_t carries waterjumptime (seeded at each ack from our own
replay, as oldbuttons is), hwsv keeps it per client (client_t, as
oldbuttons), and hwcl_pred_flags_t says whether the lock is on: the
SC1_TELEPORT_TIME bit hwsv sends on the reliable stream sets it for 2 s, as
Raven's client did, and a reliable message without the bit ends it.

This compiles the real engine/hexenworld/shared/pmove.c, the real
cl_hw_predict.inc and HWCL_PredStepPmove lifted out of cl_hw.c, against a
small analytic world (a deep pool against a ledge, traced exactly), next to
a server that runs commands as SV_RunCmd does, and checks:

  * swimming up at the ledge, a water jump out onto it: the replay from every ack
    (four commands behind, as at a 56 ms round trip) lands exactly where
    the server is, every command of the way;
  * a teleport lock: with the flag the replay holds still as the server
    does; without a lock both walk, and agree;
  * the pre-fix step (both fields memset to 0) is seen to relaunch the jump
    and to walk through the lock;

and pins the wiring: the C oracle's SV_RunCmd loads and stores client_t's waterjumptime and
sets no pmove field the model above does not, HWCL_LocalPredFlags reads the
lock, HWCL_ParseInventoryUpdate sets it from bit 6, HWCL_Frame ends it at a
reliable message, and disconnect, svc_serverdata and "changing" clear it.

Every run also applies a list of mutations to the sources in memory and
requires each to be caught (the first is the pre-fix client), so a check
that has gone blind fails here. Needs python3, rustc and a C compiler; compatibility.yml.

  python3 tools/test_hw_pmove_carry.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

from hw_prediction_fixture import prediction_lib

ROOT = Path(__file__).resolve().parents[1]
CLHW = "engine/hexen2/cl_hw.c"
INC = "engine/hexen2/cl_hw_predict.inc"
PRED = "engine/rust/src/cl_predict_hw.rs"
PRED_SOURCE = (ROOT / PRED).read_text()
PMOVE_C = "engine/hexenworld/shared/pmove.c"
PMOVE_H = "engine/hexenworld/shared/pmove.h"
SVUSER = "engine/rust/sv_user_hw/tests/sv_user_replay.c"
SERVER_H = "engine/hexenworld/server/server.h"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
typedef float vec_t;
typedef vec_t vec3_t[3];
typedef struct qmodel_s { int unused; } qmodel_t;
typedef struct hull_s { int unused; } hull_t;
#define H2W_INTEGRATED 1
#define PITCH 0
#define YAW 1
#define ROLL 2
#define CONTENTS_EMPTY -1
#define CONTENTS_SOLID -2
#define CONTENTS_WATER -3
#define CONTENTS_SLIME -4
#define CONTENTS_LAVA -5
#define MOVETYPE_NONE 0
#define MOVETYPE_WALK 3
#define MOVETYPE_FLY 5
#define DotProduct(x,y)		((x)[0]*(y)[0]+(x)[1]*(y)[1]+(x)[2]*(y)[2])
#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorAdd(a,b,c)	((c)[0] = (a)[0] + (b)[0], (c)[1] = (a)[1] + (b)[1], (c)[2] = (a)[2] + (b)[2])
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorLength(a)		sqrt ((a)[0] * (a)[0] + (a)[1] * (a)[1] + (a)[2] * (a)[2])
#define VectorScale(a,s,b)	((b)[0] = (a)[0] * (s), (b)[1] = (a)[1] * (s), (b)[2] = (a)[2] * (s))
#define VectorMA(a,s,b,c)	((c)[0] = (a)[0] + (s) * (b)[0], (c)[1] = (a)[1] + (s) * (b)[1], (c)[2] = (a)[2] + (s) * (b)[2])
#define CrossProduct(v1,v2,c)	((c)[0] = (v1)[1]*(v2)[2] - (v1)[2]*(v2)[1], (c)[1] = (v1)[2]*(v2)[0] - (v1)[0]*(v2)[2], (c)[2] = (v1)[0]*(v2)[1] - (v1)[1]*(v2)[0])
static void Con_Printf (const char *fmt, ...) { (void) fmt; }
static void Con_DPrintf (const char *fmt, ...) { (void) fmt; }
static float VectorNormalize (vec3_t v)
{
	float length = (float)sqrt (DotProduct (v, v));
	if (length) { float il = 1 / length; v[0] *= il; v[1] *= il; v[2] *= il; }
	return length;
}
static void AngleVectors (const vec3_t angles, vec3_t forward, vec3_t right, vec3_t up)
{
	double a, sr, sp, sy, cr, cp, cy;
	a = angles[YAW] * (M_PI * 2 / 360); sy = sin (a); cy = cos (a);
	a = angles[PITCH] * (M_PI * 2 / 360); sp = sin (a); cp = cos (a);
	a = angles[ROLL] * (M_PI * 2 / 360); sr = sin (a); cr = cos (a);
	forward[0] = cp * cy; forward[1] = cp * sy; forward[2] = -sp;
	right[0] = (-1 * sr * sp * cy + -1 * cr * -sy); right[1] = (-1 * sr * sp * sy + -1 * cr * cy); right[2] = -1 * sr * cp;
	up[0] = (cr * sp * cy + -sr * -sy); up[1] = (cr * sp * sy + -sr * cy); up[2] = cr * cp;
}
double realtime = 1000.0;
'''

WORLD = r'''
/* ---- the world: a deep pool (floor z = -200, water up to z = 0) against
 * a ledge (x > 100 solid below z = 20), traced exactly for the player box
 * (x +- 16, z 0..56); y is open. ---- */
#define FLOOR_Z	-200.0f
#define LEDGE_X	100.0f
#define LEDGE_Z	20.0f
static int box_solid (const vec3_t p)
{
	return (p[0] + 16 > LEDGE_X && p[2] < LEDGE_Z) || p[2] < FLOOR_Z;
}
int PM_PointContents (vec3_t p)
{
	if ((p[0] > LEDGE_X && p[2] < LEDGE_Z) || p[2] < FLOOR_Z)
		return CONTENTS_SOLID;
	if (p[2] < 0)
		return CONTENTS_WATER;
	return CONTENTS_EMPTY;
}
qboolean PM_TestPlayerPosition (vec3_t p) { return !box_solid (p); }
int PM_HullPointContents (hull_t *hull, int num, vec3_t p) { (void) hull; (void) num; return PM_PointContents (p); }
void PM_InitBoxHull (void) {}

/* The interval of t in [0,1] where start + t * (end - start) satisfies
 * v * sign > bound (sign +1) or v < bound (sign -1). */
static int halfspace (float s, float e, float bound, int greater, double *t0, double *t1)
{
	int in_s = greater ? s > bound : s < bound;
	int in_e = greater ? e > bound : e < bound;
	double tc = (s == e) ? 0 : (bound - s) / (double)(e - s);
	if (in_s && in_e) { *t0 = 0; *t1 = 1; return 1; }
	if (!in_s && !in_e) return 0;
	if (in_s) { *t0 = 0; *t1 = tc; } else { *t0 = tc; *t1 = 1; }
	return 1;
}
pmtrace_t PM_PlayerMove (vec3_t start, vec3_t end)
{
	pmtrace_t tr;
	double best = 2, a0, a1, b0, b1, t;
	vec3_t n = {0, 0, 0};
	int i;

	memset (&tr, 0, sizeof(tr));
	tr.ent = -1;
	if (box_solid (start))
	{
		tr.allsolid = tr.startsolid = true;
		tr.fraction = 0;
		VectorCopy (start, tr.endpos);
		tr.ent = 0;
		return tr;
	}
	/* the pool floor */
	if (halfspace (start[2], end[2], FLOOR_Z, 0, &a0, &a1) && a0 < best)
	{
		best = a0; n[0] = 0; n[2] = 1;
	}
	/* the ledge: x + 16 > LEDGE_X and z < LEDGE_Z at once */
	if (halfspace (start[0] + 16, end[0] + 16, LEDGE_X, 1, &a0, &a1) &&
			halfspace (start[2], end[2], LEDGE_Z, 0, &b0, &b1))
	{
		t = a0 > b0 ? a0 : b0;
		if (t <= a1 && t <= b1 && t < best)
		{
			best = t;
			n[0] = a0 > b0 ? -1.0f : 0; n[2] = a0 > b0 ? 0 : 1.0f;
		}
	}
	if (best > 1)
	{
		tr.fraction = 1;
		VectorCopy (end, tr.endpos);
		return tr;
	}
	/* stop a hair short, as the BSP trace's DIST_EPSILON does */
	{
		vec3_t d;
		double len;
		VectorSubtract (end, start, d);
		len = VectorLength (d);
		t = len > 0 ? best - 0.03125 / len : 0;
	}
	if (t < 0)
		t = 0;
	tr.fraction = (float)t;
	for (i = 0; i < 3; i++)
		tr.endpos[i] = start[i] + (float)t * (end[i] - start[i]);
	VectorCopy (n, tr.plane.normal);
	tr.ent = 0;
	return tr;
}
'''

# What cl_hw.c's HWCL_PredStepPmove needs from the rest of cl_hw.c.
CLIENT_STUBS = r'''
static physent_t hwcl_pred_physents[MAX_PHYSENTS];
static int hwcl_pred_numphysents;
static void HWCL_PredWorldOnly (void)
{
	memset (&hwcl_pred_physents[0], 0, sizeof(hwcl_pred_physents[0]));
	hwcl_pred_numphysents = 1;
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL: "); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

/* ---- the server: SV_RunCmd's pmove setup and write-back, for one player.
 * Never memsets pmove, as hwsv does not.  The fields it sets are pinned
 * against the same C oracle as the Rust server by the Python side. ---- */
typedef struct
{
	vec3_t	origin, velocity;
	int	oldbuttons;
	float	waterjumptime;		/* client_t's, the fix */
	float	teleport_left;		/* .teleport_time - sv.time */
} sv_player_t;

static void sv_runcmd (sv_player_t *pl, const hwcl_usercmd_t *c)
{
	VectorCopy (pl->origin, pmove.origin);
	VectorCopy (pl->velocity, pmove.velocity);
	VectorCopy (c->angles, pmove.angles);
	pmove.spectator = 0;
	pmove.waterjumptime = pl->waterjumptime;
	pmove.numphysent = 1;
	memset (&pmove.physents[0], 0, sizeof(pmove.physents[0]));
	pmove.cmd.msec = (byte)c->msec;
	VectorCopy (c->angles, pmove.cmd.angles);
	pmove.cmd.forwardmove = (short)c->forwardmove;
	pmove.cmd.sidemove = (short)c->sidemove;
	pmove.cmd.upmove = (short)c->upmove;
	pmove.cmd.buttons = (byte)c->buttons;
	pmove.cmd.impulse = (byte)c->impulse;
	pmove.dead = 0;
	pmove.oldbuttons = pl->oldbuttons;
	pmove.hasted = 1;
	pmove.movetype = MOVETYPE_WALK;
	pmove.crouched = 0;
	pmove.teleport_time = (float)(realtime + pl->teleport_left);
	PlayerMove ();
	pl->oldbuttons = pmove.oldbuttons;
	pl->waterjumptime = pmove.waterjumptime;
	VectorCopy (pmove.origin, pl->origin);
	VectorCopy (pmove.velocity, pl->velocity);
}

#define N	120
#define LAG	4
static hwcl_predict_t pr;
static sv_player_t hist[N + 1];

typedef struct { double max_err; int jumped, max_err_at; float final_x, final_z; } result_t;

/* The client sends command n, the server has run up to n - LAG and acked
 * it; the replay from that ack must be where the server is after n. */
static result_t session (const vec3_t start, int upmove, float teleport_left, qboolean teleported)
{
	sv_player_t sv;
	hwcl_pred_flags_t f;
	hwcl_usercmd_t c;
	hwcl_pred_replay_t replay;
	result_t r;
	int n, i;

	memset (&r, 0, sizeof(r));
	memset (&sv, 0, sizeof(sv));
	memset (&pmove, 0, sizeof(pmove));
	VectorCopy (start, sv.origin);
	sv.teleport_left = teleport_left;
	memset (&f, 0, sizeof(f));
	f.hasted = 1;
	f.movetype = MOVETYPE_WALK;
	f.teleported = teleported;
	memset (&c, 0, sizeof(c));
	c.forwardmove = 200;
	c.upmove = upmove;
	c.msec = 14;
	HWCL_PredReset (&pr);
	hist[0] = sv;
	HWCL_PredAck (&pr, 0, sv.origin, sv.velocity, &f, 0, realtime, HWCL_PRED_SNAP_DIST);
	for (n = 1; n <= N; n++)
	{
		int ack = n - LAG > 0 ? n - LAG : 0;
		double e = 0;

		HWCL_PredRecord (&pr, n, &c);
		sv_runcmd (&sv, &c);
		hist[n] = sv;
		if (sv.waterjumptime > 0)
			r.jumped = 1;
		HWCL_PredAck (&pr, ack, hist[ack].origin, hist[ack].velocity, &f, 0, realtime, HWCL_PRED_SNAP_DIST);
		if (HWCL_PredBegin (&pr, &replay) < 0)
		{
			CHECK (0, "the replay fell back at command %d", n);
			continue;
		}
		HWCL_PredSteps (&pr, &replay, HWCL_PredStepPmove, NULL);
		for (i = 0; i < 3; i++)
			e += (replay.state.origin[i] - sv.origin[i]) * (replay.state.origin[i] - sv.origin[i]);
		e = sqrt (e);
		if (e > r.max_err)
		{
			r.max_err = e;
			r.max_err_at = n;
		}
	}
	r.final_x = sv.origin[0];
	r.final_z = sv.origin[2];
	return r;
}

int main (void)
{
	vec3_t pool = {40, 0, -60}, ledge = {200, 0, 20};
	result_t w, t, u;
	float ledge_x;

	movevars.gravity = 800; movevars.stopspeed = 100; movevars.maxspeed = 320;
	movevars.spectatormaxspeed = 500; movevars.accelerate = 10; movevars.airaccelerate = 0.7f;
	movevars.wateraccelerate = 10; movevars.friction = 6; movevars.waterfriction = 1;
	movevars.entgravity = 1;

	/* 1. swimming up at the ledge: the server water-jumps out onto it */
	w = session (pool, 200, -1.0f, false);
	CHECK (w.jumped, "the server never water-jumped: the scene is wrong");
	ledge_x = LEDGE_X - 16;
	CHECK (w.final_z >= LEDGE_Z - 0.01f && w.final_x > ledge_x + 1,
		"the server should end on the ledge (at %.2f, %.2f)", w.final_x, w.final_z);
	CHECK (w.max_err < 0.01, "water jump: the replay is %.3f units off the server at command %d",
		w.max_err, w.max_err_at);

	/* 2. a teleport lock: the server ignores the move keys, so must we */
	t = session (ledge, 0, 0.7f, true);
	CHECK (fabs (t.final_x - ledge[0]) < 0.01, "locked: the server should not walk (moved %.2f)", t.final_x - ledge[0]);
	CHECK (t.max_err < 0.01, "teleport lock: the replay is %.3f units off the server at command %d",
		t.max_err, t.max_err_at);
	u = session (ledge, 0, -1.0f, false);
	CHECK (u.final_x - ledge[0] > 100, "unlocked: the server walks (moved %.2f)", u.final_x - ledge[0]);
	CHECK (u.max_err < 0.01, "no lock: the replay is %.3f units off the server at command %d",
		u.max_err, u.max_err_at);

	printf ("water jump: server onto the ledge at (%.1f, %.1f), replay max error %.4f; "
		"teleport lock: replay max error %.4f; walking: %.4f\n",
		w.final_x, w.final_z, w.max_err, t.max_err, u.max_err);
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def load():
    return {PRED: PRED_SOURCE, **{p: (ROOT / p).read_text()
                                 for p in (CLHW, INC, PMOVE_C, PMOVE_H, SVUSER, SERVER_H)}}


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\n[^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def usercmd_typedef(src):
    m = re.search(r"^typedef struct\n\{\n\tvec3_t angles;\n.*?^\} hwcl_usercmd_t;", src, re.S | re.M)
    if not m:
        raise ValueError("hwcl_usercmd_t typedef not found in cl_hw.c")
    return m.group(0) + "\n"


def pmove_source(src):
    body = src[PMOVE_C]
    head = "#ifdef H2W_INTEGRATED\n#include \"../../hexen2/quakedef.h\"\n#include \"pmove.h\"\n#else\n#include \"quakedef.h\"\n#endif\n"
    if head not in body:
        raise ValueError("pmove.c's include block changed")
    return src[PMOVE_H] + body.replace(head, "")


# The pmove fields sv_runcmd above sets, which must be the fields SV_RunCmd sets.
SV_FIELDS = {"origin", "velocity", "angles", "spectator", "waterjumptime", "numphysent", "physents",
             "cmd", "dead", "oldbuttons", "hasted", "movetype", "crouched", "teleport_time"}


def source_checks(src):
    errs = []
    sv = src[SVUSER]
    try:
        run = function_body(sv, "SV_RunCmd")
    except ValueError as e:
        return [str(e)]
    code = "\n".join(l for l in run.splitlines() if not l.lstrip().startswith("//"))
    fields = set(re.findall(r"\bpmove\.(\w+)(?:\[[^\]]*\])?(?:\.\w+)?\s*=[^=]", code))
    fields |= set(re.findall(r"VectorCopy \([^,]+, pmove\.(\w+)\)", code))
    if fields != SV_FIELDS:
        errs.append("SV_RunCmd's pmove inputs changed (%s): the harness's sv_runcmd must follow"
                    % ", ".join(sorted(fields ^ SV_FIELDS)))
    i = code.find("pmove.waterjumptime = host_client->waterjumptime;")
    p = code.find("\tPlayerMove ();")
    j = code.find("host_client->waterjumptime = pmove.waterjumptime;")
    if i < 0 or j < 0 or p < 0 or not i < p < j:
        errs.append("SV_RunCmd must load pmove.waterjumptime from client_t before PlayerMove and store it after")
    if "pmove.teleport_time = realtime + (sv_player->v.teleport_time - sv.time);" not in code:
        errs.append("SV_RunCmd's teleport_time changed: the harness's server must follow")
    if not re.search(r"\tint\t\toldbuttons;\n\tfloat\t\twaterjumptime;", src[SERVER_H]):
        errs.append("client_t must keep waterjumptime beside oldbuttons")

    cl = src[CLHW]
    try:
        flags = function_body(cl, "HWCL_LocalPredFlags")
        inv = function_body(cl, "HWCL_ParseInventoryUpdate")
        frame = function_body(cl, "HWCL_Frame")
        for fn in ("HWCL_Disconnect", "HWCL_ParseServerData", "HWCL_Changing"):
            if "hwcl_teleport_until = 0;" not in function_body(cl, fn):
                errs.append("%s must clear the teleport lock" % fn)
    except ValueError as e:
        return errs + [str(e)]
    if "flags->teleported = realtime < hwcl_teleport_until;" not in flags:
        errs.append("HWCL_LocalPredFlags must report the teleport lock")
    if "if (sc1 & (1u << 6))\n\t\thwcl_teleport_until = realtime + HWCL_PRED_TELEPORT_HOLD;" not in inv:
        errs.append("HWCL_ParseInventoryUpdate must lock on SC1_TELEPORT_TIME (bit 6)")
    if not re.search(r"\t\treliable_before = hwcl_netchan\.incoming_reliable_sequence;\n"
                     r"\t\tif \(!HWNetchan_Process \(&hwcl_netchan\)\)\n\t\t\tcontinue;\n"
                     r"(?:\t\t/\*.*\n(?:\t\t \*.*\n)*)?"
                     r"\t\tif \(hwcl_netchan\.incoming_reliable_sequence != reliable_before\)\n"
                     r"\t\t\thwcl_teleport_until = 0;\n", frame):
        errs.append("HWCL_Frame must end the teleport lock at each reliable message, before parsing it")
    elif frame.find("hwcl_teleport_until = 0;") > frame.find("HWCL_ParseServerMessage ();"):
        errs.append("HWCL_Frame must end the lock before HWCL_ParseServerMessage")
    if not re.search(r"#define HWCL_PRED_TELEPORT_HOLD\s+2\.0\b", src[INC]):
        errs.append("HWCL_PRED_TELEPORT_HOLD must be Raven's 2 seconds")
    return errs


def build_and_run(cc, src, td):
    try:
        prog = (PRELUDE + pmove_source(src) + WORLD + usercmd_typedef(src[CLHW]) + src[INC]
                + CLIENT_STUBS + function_body(src[CLHW], "HWCL_PredStepPmove") + HARNESS)
    except ValueError as e:
        return ["extraction: %s" % e], ""
    c = Path(td) / "p.c"
    exe = Path(td) / "p"
    c.write_text(prog)
    mutant = src[PRED] if src[PRED] != PRED_SOURCE else None
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-Wall", "-Wno-unused-function", "-Wno-unused-variable",
                        "-Wno-unused-but-set-variable", "-o", str(exe), str(c), *prediction_lib(td, mutant), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return ["does not build:\n" + r.stderr[-3000:]], ""
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return [l for l in r.stdout.splitlines() if l.startswith("FAIL")] or ["harness failed"], r.stdout
    return [], r.stdout


def check(cc, src, td):
    errs = source_checks(src)
    run_errs, out = build_and_run(cc, src, td)
    return errs + run_errs, out


def sub(src, path, old, new):
    if old not in src[path]:
        raise SystemExit("FAIL: mutant anchor not found in %s: %r" % (path, old))
    out = dict(src)
    out[path] = src[path].replace(old, new, 1)
    return out


def chain(*muts):
    def apply(s):
        for m in muts:
            s = m(s)
        return s
    return apply


STEP_LOAD = "\tpmove.waterjumptime = state->waterjumptime;\n"
STEP_STORE = "\tstate->waterjumptime = pmove.waterjumptime;\n"
STEP_TELE = "\tpmove.teleport_time = flags->teleported ? (float)(realtime + 10.0) : 0;\n"

MUTANTS = [
    ("the pre-fix step: waterjumptime and teleport_time memset to 0",
     chain(lambda s: sub(s, CLHW, STEP_LOAD, ""), lambda s: sub(s, CLHW, STEP_STORE, ""),
           lambda s: sub(s, CLHW, STEP_TELE, ""))),
    ("the step does not load waterjumptime", lambda s: sub(s, CLHW, STEP_LOAD, "")),
    ("the step does not store waterjumptime", lambda s: sub(s, CLHW, STEP_STORE, "")),
    ("the step ignores the teleport lock", lambda s: sub(s, CLHW, STEP_TELE, "")),
    ("the lock's time is behind", lambda s: sub(s, CLHW, "(float)(realtime + 10.0) : 0;", "(float)(realtime - 10.0) : 0;")),
    ("the ack seeds waterjumptime 0", lambda s: sub(s, PRED, "self.ack_state = last.after;",
        "self.ack_state = last.after; self.ack_state.waterjumptime = 0.0;")),
    ("hwsv keeps waterjumptime in the global pmove",
     lambda s: sub(s, SVUSER, "\tpmove.waterjumptime = host_client->waterjumptime;\n", "")),
    ("hwsv does not store waterjumptime",
     lambda s: sub(s, SVUSER, "\thost_client->waterjumptime = pmove.waterjumptime;\n", "")),
    ("HWCL_LocalPredFlags never locks",
     lambda s: sub(s, CLHW, "flags->teleported = realtime < hwcl_teleport_until;", "flags->teleported = false;")),
    ("bit 6 ignored",
     lambda s: sub(s, CLHW, "\tif (sc1 & (1u << 6))\n\t\thwcl_teleport_until = realtime + HWCL_PRED_TELEPORT_HOLD;\n", "")),
    ("the lock never ends early",
     lambda s: sub(s, CLHW, "\t\tif (hwcl_netchan.incoming_reliable_sequence != reliable_before)\n\t\t\thwcl_teleport_until = 0;\n", "")),
    ("changing keeps the lock",
     lambda s: sub(s, CLHW, "\tcl.intermission = 0;\n\thwcl_teleport_until = 0;\n", "\tcl.intermission = 0;\n")),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    src = load()
    with tempfile.TemporaryDirectory() as td:
        errs, out = check(cc, src, td)
        if errs:
            sys.exit("FAIL:\n  " + "\n  ".join(errs))
        if args.no_mutants:
            return
        blind = [name for name, mut in MUTANTS if not check(cc, mut(src), td)[0]]
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        pre = check(cc, MUTANTS[0][1](src), td)[0]
    info = out.splitlines()[0]
    bug = "; ".join(e[:90] for e in pre if "off the server" in e)
    print("PASS HexenWorld prediction carries waterjumptime and the teleport lock (#652): %s. Pre-fix: %s. "
          "%d mutants caught" % (info, bug or "?", len(MUTANTS)))


if __name__ == "__main__":
    main()
