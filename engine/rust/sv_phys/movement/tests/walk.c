/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Client movement: link this adapter against one implementation only. */
#define WALK
#include "engine.h"
#include "world.h"

#if defined(VM_CALLBACKS) && !defined(SV_HW)
int		Phys_TryPhysics_Client (edict_t *ent, int num);
#endif

/* ------------------------------------------------------------------------ */
/* directed worlds: a pool, and a stair                                     */
/* ------------------------------------------------------------------------ */

static const vec3_t	pmins = { -16, -16, -24 }, pmaxs = { 16, 16, 32 };

/* every hull of the world one small tree, with the player hull's clip box
 * the player's own, so the planes bound the origin exactly */
static void world_tree (int nnodes, int nplanes)
{
	int	h;
	for (h = 0; h < MAX_MAP_HULLS; h++)
	{
		models[1].hulls[h].clipnodes = clipnodes[1][0];
		models[1].hulls[h].planes = planes[1];
		models[1].hulls[h].firstclipnode = 0;
		models[1].hulls[h].lastclipnode = nnodes - 1;
		if (h)
		{
			VectorCopy (pmins, models[1].hulls[h].clip_mins);
			VectorCopy (pmaxs, models[1].hulls[h].clip_maxs);
		}
	}
	(void) nplanes;
}

static void axial (int k, int type, float dist)
{
	memset (&planes[1][k], 0, sizeof (mplane_t));
	planes[1][k].type = (byte) type;
	planes[1][k].normal[type] = 1;
	planes[1][k].dist = dist;
}

/* water from z = 0 down to a floor, open air above: SV_CheckWater's three
 * levels are its feet, its middle and its eyes against the surface */
static float	pool_floor;
static void gen_pool (void)
{
	pool_floor = -frand (60, 200);
	axial (0, 2, 0);
	axial (1, 2, pool_floor);
	clipnodes[1][0][0].planenum = 0;
	clipnodes[1][0][0].children[0] = CONTENTS_EMPTY;
	clipnodes[1][0][0].children[1] = 1;
	clipnodes[1][0][1].planenum = 1;
	clipnodes[1][0][1].children[0] = CONTENTS_WATER;
	clipnodes[1][0][1].children[1] = CONTENTS_SOLID;
	world_tree (2, 2);
}

/* a step: a low floor, and past x = 0 a floor `rise' higher */
static float	stair_rise;
static int	stair_axis, stair_slope;
static void gen_stair (void)
{
	static const float	rises[] = { 1, 4, 8, 12, 16, 17.5f, 18, 18.5f, 24, 40 };
	stair_rise = rises[rnd () % 10];
	stair_axis = (int) (rnd () % 2);	/* the step runs along x or along y */
	stair_slope = 0;
	if (host_frametime == 1.0 / 32)	/* the exact-threshold case wants a wall */
		stair_rise = chance (50) ? 24 : 40;
	else if (chance (35))
		stair_slope = chance (50) ? 1 : 2;
	if (stair_slope == 1)	/* a step too high to clear, so the step-down
				 * lands back on the slope */
		stair_rise = chance (50) ? 24 : 40;
	if (stair_slope == 2)	/* a low step, cleared onto a ramp */
		stair_rise = (float) (4 + rnd () % 13);
	axial (0, stair_axis, 0);
	axial (1, 2, stair_rise);
	axial (2, 2, 0);
	if (stair_slope == 1)
	{
		/* the low floor a slope whose normal's z is exactly 0.7f: the
		 * step-down's `> 0.7' (a double) refuses it, `>= 0.7f' would not */
		memset (&planes[1][2], 0, sizeof (mplane_t));
		planes[1][2].normal[stair_axis] = 0.71414284f;
		planes[1][2].normal[2] = 0.7f;
		planes[1][2].type = (byte) (3 + stair_axis);
		planes[1][2].dist = 0;
	}
	else if (stair_slope == 2)
	{
		/* the high floor a ramp rising away from the step: the step-up's
		 * forward move hits only it, a floor, so its clip is 1 -- no bit 2
		 * -- while the first move's wall trace is still stored */
		memset (&planes[1][1], 0, sizeof (mplane_t));
		planes[1][1].normal[stair_axis] = -0.6f;
		planes[1][1].normal[2] = 0.8f;
		planes[1][1].type = (byte) (3 + stair_axis);
		planes[1][1].dist = 0.8f * stair_rise;
	}
	clipnodes[1][0][0].planenum = 0;
	clipnodes[1][0][0].children[0] = 1;	/* x > 0: the high floor */
	clipnodes[1][0][0].children[1] = 2;
	clipnodes[1][0][1].planenum = 1;
	clipnodes[1][0][1].children[0] = CONTENTS_EMPTY;
	clipnodes[1][0][1].children[1] = CONTENTS_SOLID;
	clipnodes[1][0][2].planenum = 2;
	clipnodes[1][0][2].children[0] = CONTENTS_EMPTY;
	clipnodes[1][0][2].children[1] = CONTENTS_SOLID;
	world_tree (3, 3);
}

/* empty: every hull one empty leaf, for SV_TryUnstick's exact 4 */
static void gen_empty (void)
{
	axial (0, 2, -100000);
	clipnodes[1][0][0].planenum = 0;
	clipnodes[1][0][0].children[0] = CONTENTS_EMPTY;
	clipnodes[1][0][0].children[1] = CONTENTS_EMPTY;
	world_tree (1, 1);
}

static int	world_kind;	/* 0 random, 1 pool, 2 stair, 3 empty */

/* ------------------------------------------------------------------------ */
/* the player                                                               */
/* ------------------------------------------------------------------------ */

#define PL	1	/* the player's edict, client slot 1 */

static float odd_or (float x)
{
	return chance (2) ? odd_value () : x;
}

static void gen_player (edict_t *e)
{
	static const vec3_t	cmins = { -16, -16, 0 }, cmaxs = { 16, 16, 28 };
	int	k, crouch = chance (25) && world_kind == 0;

	e->free = false;
	e->v.solid = chance (5) ? SOLID_BSP : SOLID_SLIDEBOX;
	if (e->v.solid == SOLID_BSP)
		e->v.modelindex = 0;	/* a BSP mover, as only the mover */
	e->v.movetype = MOVETYPE_WALK;
	VectorCopy (crouch ? cmins : pmins, e->v.mins);
	VectorCopy (crouch ? cmaxs : pmaxs, e->v.maxs);
	VectorSubtract (e->v.maxs, e->v.mins, e->v.size);
	e->v.hull = 0;
	place (e);
	for (k = 0; k < 2; k++)
		e->v.velocity[k] = chance (15) ? 0 : (chance (50) ? (chance (50) ? 320 : -320) : frand (-450, 450));
	e->v.velocity[2] = chance (60) ? 0 : frand (-300, 270);
	e->v.velocity[rnd () % 3] = odd_or (e->v.velocity[0]);
	e->v.flags = (float) ((chance (65) ? FL_ONGROUND : 0) | (chance (8) ? FL_WATERJUMP : 0) | FL_CLIENT);
	e->v.waterlevel = (float) (rnd () % 4);
	/* whatever it was last frame: SV_CheckWater resets it */
	e->v.watertype = chance (50) ? CONTENTS_EMPTY : (chance (50) ? CONTENTS_WATER : CONTENTS_LAVA);
	for (k = 0; k < 3; k++)
		e->v.v_angle[k] = (k == 2) ? 0 : frand (-90, 360);
	e->v.view_ofs[2] = crouch ? 24 : 50;
	if (world_kind == 1)	/* in the pool, at every depth */
	{
		e->v.origin[2] = frand (pool_floor + 25, 40);
		if (chance (40))
			e->v.velocity[2] = frand (-100, 100);
	}
	else if (world_kind == 2)	/* on the low floor, walking at the step */
	{
		int	a = stair_axis, b = 1 - stair_axis;
		e->v.origin[a] = -frand (0.5f, 24);
		e->v.origin[b] = frand (-100, 100);
		e->v.origin[2] = chance (70) ? 0.03125f : frand (0, 3);
		if (stair_slope == 1)	/* on the slope near the step, falling */
		{
			e->v.origin[a] = -frand (0.2f, 2);
			e->v.origin[2] = 0.03125f - 0.71414284f / 0.7f * e->v.origin[a];
		}
		e->v.velocity[a] = chance (70) ? 320 : frand (50, 450);
		e->v.velocity[b] = chance (50) ? 0 : frand (-200, 200);
		e->v.velocity[2] = chance (70) ? 0 : frand (-50, 270);
		if (stair_slope == 1)
			e->v.velocity[2] = -frand (30, 300);
		/* facing the step: SV_WallFriction cuts the slide (d < 0) */
		if (chance (40))
		{
			VectorClear (e->v.v_angle);
			e->v.v_angle[1] = a ? 90 : 0;
		}
		e->v.flags = (float) ((int) e->v.flags | FL_ONGROUND);
		e->v.waterlevel = 0;
		/* SV_WalkMove's `< 0.03125' progress test, exactly at the edge: with
		 * host_frametime 1/32 and velocity 4 the move is 0.125; from x
		 * -0.0625 against the wall at 0, the trace backs off DIST_EPSILON to
		 * frac 0.25 exactly, so the step-up's forward move (the wall is
		 * higher than a step here) ends exactly 0.03125 from where it began */
		if (host_frametime == 1.0 / 32 && chance (70))
		{
			static const float	vx[] = { 4, 4, 4, 2, 8, 3.9999998f, 4.0000005f };
			e->v.origin[a] = -0.0625f;
			e->v.origin[2] = 0;
			e->v.velocity[a] = vx[rnd () % 7];
			e->v.velocity[b] = chance (70) ? 0 : (chance (50) ? 1 : 4);
			e->v.velocity[2] = 0;
		}
	}
	else if (world_kind == 3)	/* open space, at integer positions */
	{
		for (k = 0; k < 3; k++)
			e->v.origin[k] = (float) ((int) (rnd () % 401) - 200);
	}
	VectorCopy (e->v.origin, e->v.oldorigin);
	if (chance (40))	/* where it was last frame */
		for (k = 0; k < 3; k++)
			e->v.oldorigin[k] += chance (50) ? 0 : frand (-24, 24);
	e->v.nextthink = chance (70) ? 0 : (float) sv.time;
	e->v.think = 500;
	e->v.touch = chance (50) ? 600 : 0;	/* its own touch: self is the player */
	SV_LinkEdict (e, false);
}

enum { K_CHECKSTUCK, K_CHECKWATER, K_WALLFRICTION, K_TRYUNSTICK, K_WALKMOVE, K_CLIENT, NKINDS };
static const char *const kind_names[NKINDS] =
	{ "SV_CheckStuck", "SV_CheckWater", "SV_WallFriction", "SV_TryUnstick", "SV_WalkMove", "SV_Physics_Client" };

typedef struct
{
	int	kind;
	edict_t	*ent;
	vec3_t	oldvel;
	trace_t	trace;
	int	num;
} call_t;

static long	st_kind[NKINDS], st_fatal, st_qc, st_moved, st_stepped, st_stuck_msg[3], st_unstick[2];
static long	st_water[4], st_friction, st_toss, st_inactive, st_edge4, st_edge32;
#include "records.h"

static int run_one (const call_t *c, state_t *s)
{
	s->trace = c->trace;
	switch (c->kind)
	{
#ifndef SV_HW
	case K_CHECKSTUCK:
		SV_CheckStuck (c->ent);
		return 0;
	case K_CHECKWATER:
		return SV_CheckWater (c->ent);
	case K_WALLFRICTION:
		SV_WallFriction (c->ent, &s->trace);
		return 0;
	case K_TRYUNSTICK:
	{
		vec3_t	oldvel;
		VectorCopy (c->oldvel, oldvel);
		int result = SV_TryUnstick (c->ent, oldvel);
		if (memcmp (oldvel, c->oldvel, sizeof (oldvel)))
		{
			fprintf (stderr, "MISMATCH: SV_TryUnstick modified oldvel\n");
			exit (1);
		}
		return result;
	}
	case K_WALKMOVE:
		SV_WalkMove (c->ent);
		return 0;
	default:
		SV_Physics_Client (c->ent, c->num);
		return 0;
#else
	default:
		SV_Physics_Client (c->ent);
		return 0;
#endif
	}
}

static int has_odd (void)
{
	int	k, e;
	for (e = 0; e < NE; e++)
		for (k = 0; k < 3; k++)
			if (odd (edicts[e].v.velocity[k]) || odd (edicts[e].v.origin[k]) ||
			    odd (edicts[e].v.oldorigin[k]) ||
			    odd (edicts[e].v.absmin[k]) || odd (edicts[e].v.absmax[k]))
				return 1;
	return 0;
}

static void gen_call (call_t *c)
{
	int	k;
	edict_t	*e = &edicts[PL];

	memset (c, 0, sizeof (*c));
#ifdef SV_HW
	c->kind = K_CLIENT;
#else
	c->kind = (int) (rnd () % NKINDS);
	if (c->kind == K_CHECKWATER && chance (30))
		c->kind = K_WALKMOVE;
	if (world_kind == 3 && chance (40))	/* the exact-4 edge (see below) */
		c->kind = K_TRYUNSTICK;
#endif
	c->ent = e;
	gen_player (e);
	/* what the player runs into has touch functions, which run with the
	 * player as other */
	for (k = 2; k < NE; k++)
		if (!edicts[k].free && edicts[k].v.solid != SOLID_TRIGGER)
			edicts[k].v.touch = chance (60) ? 650 + k : 0;
	for (k = 0; k < 3; k++)
		c->oldvel[k] = chance (50) ? e->v.velocity[k] : frand (-400, 400);
	/* SV_TryUnstick's `> 4', exactly at the edge: a 2-unit push and a free
	 * 0.1f * 20 = 2 move (rounded at these origins) make exactly 4 */
	if (world_kind == 3 && c->kind == K_TRYUNSTICK)
	{
		static const float	ov[] = { 20, -20, 0, 19.99f, 20.01f, 40 };
		c->oldvel[0] = ov[rnd () % 6];
		c->oldvel[1] = chance (50) ? 0 : ov[rnd () % 6];
		c->oldvel[2] = 0;
	}
	/* SV_WallFriction's trace: a wall (the case it runs for) or anything */
	c->trace.fraction = frand (0, 1);
	switch (rnd () % 4)
	{
	case 3:
		/* d exactly 0, SV_WallFriction's `>= 0' edge: v_angle 0 makes
		 * forward exactly (1 0 0), and this normal's x is -0.5 */
		VectorClear (e->v.v_angle);
		c->trace.plane.normal[0] = -0.5f;
		c->trace.plane.normal[1] = chance (50) ? 0.8660254f : -0.8660254f;
		break;
	case 0: c->trace.plane.normal[rnd () % 2] = chance (50) ? 1 : -1; break;
	case 1: c->trace.plane.normal[0] = 0.6f; c->trace.plane.normal[1] = -0.8f; break;
	default:
		for (k = 0; k < 3; k++)
			c->trace.plane.normal[k] = frand (-1, 1);
		break;
	}
	c->num = chance (90) ? PL : 2;	/* slot 2 is never active */
	if (c->kind == K_CLIENT)
	{
		static const int	mt[] = { MOVETYPE_WALK, MOVETYPE_WALK, MOVETYPE_WALK, MOVETYPE_NONE, MOVETYPE_TOSS,
					MOVETYPE_BOUNCE, MOVETYPE_FLY, MOVETYPE_SWIM, MOVETYPE_NOCLIP, MOVETYPE_STEP };
		e->v.movetype = (float) mt[rnd () % 10];	/* STEP is a bad movetype here */
		if (chance (1))
			e->v.movetype = odd_value ();
	}
	/* stuck: the origin in solid, oldorigin free or not */
	if (c->kind == K_CHECKSTUCK && chance (50))
	{
		e->v.origin[2] -= frand (0, 30);
		SV_LinkEdict (e, false);
	}
#ifdef SV_HW
	/* HexenWorld's: oldorigin to origin, the client's move, swept */
	for (k = 0; k < 3; k++)
		e->v.oldorigin[k] = e->v.origin[k] - e->v.velocity[k] * (float) host_frametime;
	/* a long sweep stopped just short of its end by the step's wall: a
	 * fraction above 0.999, at the `< 1.0' test's edge */
	if (world_kind == 2 && chance (50))
	{
		e->v.oldorigin[stair_axis] = -100;
		e->v.origin[stair_axis] = chance (50) ? 0.01f : 0.05f;
		e->v.oldorigin[1 - stair_axis] = e->v.origin[1 - stair_axis];
		e->v.oldorigin[2] = e->v.origin[2] = 0.5f;
	}
	e->v.movetype = chance (80) ? MOVETYPE_WALK : MOVETYPE_BOUNCE;
	e->v.touch = chance (50) ? 600 : 0;
#endif
	sv_player = chance (85) ? e : &edicts[2 + (int) (rnd () % (NE - 2))];
#ifndef SV_HW
	sv_nostep.integer = chance (10);
#endif
}

static void sample (void)
{
	call_t c;
	int rc, fork_it, mt;

	n_cases++;
	gen_call (&c);
	g.self = (int) (rnd () % NE) * (int) sizeof (edict_t);
	g.other = (int) (rnd () % NE) * (int) sizeof (edict_t);
	g.time = frand (0, 10);
	dbg_len = 0;
	dbg[0] = 0;
	st_kind[c.kind]++;
	mt = isfinite (c.ent->v.movetype) ? (int) c.ent->v.movetype : -1;
	fork_it = has_odd () || (c.kind == K_CLIENT && (mt == MOVETYPE_STEP || mt < 0));
	if (fork_it)
	{
		run_child (&c);
		return;
	}
	save (&before, 0);
	rc = run_one (&c, &after);
	save (&after, rc);
	if (memcmp (&c.trace, &after.trace, sizeof (c.trace)))
		report (n_cases, "trace", "modified input");
#ifdef SV_HW
	if (before.qc == after.qc && memcmp (before.edicts[PL].v.velocity, after.edicts[PL].v.velocity, sizeof (vec3_t)))
		report (n_cases, "sweep", "changed velocity without a touch");
#else
	if (c.kind == K_CHECKWATER && rc != (c.ent->v.waterlevel > 1))
		report (n_cases, "immersion", "swimming must start above level one");
	if (c.kind == K_WALLFRICTION && before.edicts[PL].v.velocity[2] != c.ent->v.velocity[2])
		report (n_cases, "friction", "changed vertical velocity");
	if (c.kind == K_CLIENT && c.num != PL && memcmp (&before, &after, offsetof (state_t, trace)))
		report (n_cases, "inactive player", "changed state");
#endif
	canon_state (&after);
	record (&c, digest (&after));
	if (after.qc != before.qc)
		st_qc++;
	if (memcmp (before.edicts[PL].v.origin, after.edicts[PL].v.origin, sizeof (vec3_t)) != 0)
		st_moved++;
	if (strstr (after.dbg, "moved back Unstuck")) st_stuck_msg[0]++;
	if (strstr (after.dbg, "scooted Unstuck")) st_stuck_msg[1]++;
	if (strstr (after.dbg, "player is stuck")) st_stuck_msg[2]++;
	if (strstr (after.dbg, "TOSS")) st_toss++;
	if (c.kind == K_TRYUNSTICK)
		st_unstick[rc == 7]++;
	/* the designed exact-4 case (at exactly 4 the C does not return: it
	 * puts the player back and tries the next push, so the end state is
	 * the evidence only against a port that stops there) */
	if (c.kind == K_TRYUNSTICK && world_kind == 3 && (fabsf (c.oldvel[0]) == 20 || fabsf (c.oldvel[1]) == 20))
		st_edge4++;
	if (c.kind == K_WALKMOVE && world_kind == 2 && host_frametime == 1.0 / 32 && before.edicts[PL].v.origin[0] == -0.0625f)
		st_edge32++;
	if (c.kind == K_CHECKWATER)
		st_water[(int) after.edicts[PL].v.waterlevel & 3]++;
	if (c.kind == K_WALLFRICTION && memcmp (before.edicts[PL].v.velocity, after.edicts[PL].v.velocity, sizeof (vec3_t)) != 0)
		st_friction++;
	/* stepped up: SV_WalkMove sets FL_ONGROUND only for a SOLID_BSP mover,
	 * so the rise is the evidence */
	if (c.kind == K_WALKMOVE && after.edicts[PL].v.origin[2] > before.edicts[PL].v.origin[2] + 1 &&
	    after.edicts[PL].v.velocity[2] == 0)
		st_stepped++;
	if (c.kind == K_CLIENT && c.num != PL)
		st_inactive++;

}

#if defined(VM_CALLBACKS) && !defined(GENERATOR) && !defined(SV_HW)
static void cancellation_case (void)
{
	edict_t	*ent = &edicts[PL];
	vec3_t	origin;
	int	ret;

	gen_world ();
	gen_edicts ();
	VectorCopy (ent->v.origin, origin);
	clients[PL - 1].active = true;
	sv_player = ent;
	g.prethink = 200;
	fail_func = 200;
	attempts = 0;
	ret = Phys_TryPhysics_Client (ent, PL);
	if (ret != 1 || attempts != 1 ||
	    memcmp (origin, ent->v.origin, sizeof (origin)) != 0)
		report (n_cases, "walk cancellation", "continued after failed PlayerPreThink");
	fail_func = 0;
}
#endif

int main (void)
{
	int	iw, k;

	if (Phys_TargetFacts.v_v_angle != offsetof (entvars_t, v_angle) ||
	    Phys_TargetFacts.v_waterlevel != offsetof (entvars_t, waterlevel) ||
	    World_TargetFacts.v_classname != offsetof (entvars_t, classname))
	{
		fprintf (stderr, "harness bug: the target shims are not this build's\n");
		return 2;
	}
	sv_globals.self = &g.self;
	sv_globals.other = &g.other;
	sv_globals.world = &g.world;
	sv_globals.time = &g.time;
	sv_maxvelocity.value = 2000;
#ifdef SV_HW
	movevars.gravity = 800;
#else
	sv_gravity.value = 800;
	sv_globals.PlayerPreThink = &g.prethink;
	sv_globals.PlayerPostThink = &g.postthink;
	g.prethink = 700;
	g.postthink = 701;
	svs.clients = clients;
	svs.maxclients = NCLIENTS_HARNESS;
	clients[PL - 1].active = true;
#endif

	for (iw = 0; iw < 3000; iw++)
	{
		gen_world ();
		corner = chance (12);
		if (corner)
			gen_corner ();
		world_kind = chance (15) ? 1 : (chance (20) ? 2 : (chance (10) ? 3 : 0));
		host_frametime = chance (60) ? 1.0 / 72 : (chance (50) ? 0.05 : (double) frand (0.001f, 0.1f));
		if (world_kind == 2 && chance (40))
			host_frametime = 1.0 / 32;
		if (world_kind == 1)
			gen_pool ();
		else if (world_kind == 2)
			gen_stair ();
		else if (world_kind == 3)
			gen_empty ();
		gen_edicts ();
		sv.time = chance (50) ? 1.0 + iw * 0.1 : (double) frand (0, 100);
		for (k = 0; k < 40; k++)
			sample ();
	}

	printf ("outcomes: calls:");
	for (k = 0; k < NKINDS; k++)
		printf (" %s %ld", kind_names[k], st_kind[k]);
	printf ("\n          player moved %ld, stepped up onto ground %ld, QuakeC calls in %ld cases, tosses %ld\n"
		"          CheckStuck moved back/scooted/stuck %ld/%ld/%ld; TryUnstick freed/7 %ld/%ld\n"
		"          waterlevel 0/1/2/3 %ld/%ld/%ld/%ld; wall friction %ld; inactive slots %ld\n"
		"          forked %ld, %ld reached the fatal\n",
		st_moved, st_stepped, st_qc, st_toss, st_stuck_msg[0], st_stuck_msg[1], st_stuck_msg[2],
		st_unstick[0], st_unstick[1], st_water[0], st_water[1], st_water[2], st_water[3],
		st_friction, st_inactive, n_forked, st_fatal);

#ifndef SV_HW
	for (k = 0; k < NKINDS; k++)
		floor_check (kind_names[k], st_kind[k], 10000);
	floor_check ("a player that moved", st_moved, 10000);
	floor_check ("a step up onto ground", st_stepped, 300);
	floor_check ("CheckStuck: moved back", st_stuck_msg[0], 100);
	floor_check ("CheckStuck: scooted", st_stuck_msg[1], 100);
	floor_check ("CheckStuck: still stuck", st_stuck_msg[2], 100);
	floor_check ("TryUnstick: freed", st_unstick[0], 300);
	floor_check ("TryUnstick: still not moving", st_unstick[1], 300);
	floor_check ("waterlevel 1", st_water[1], 100);
	floor_check ("waterlevel 2", st_water[2], 100);
	floor_check ("waterlevel 3", st_water[3], 100);
	floor_check ("wall friction", st_friction, 1000);
	floor_check ("a tossed player", st_toss, 300);
	floor_check ("an inactive slot", st_inactive, 300);
	floor_check ("the bad-movetype fatal", st_fatal, 300);
	floor_check ("a TryUnstick at the exact-4 edge", st_edge4, 300);
	floor_check ("a WalkMove at the 0.03125 edge", st_edge32, 100);
#if defined(VM_CALLBACKS) && !defined(GENERATOR)
	cancellation_case ();
#endif
#else
	floor_check ("SV_Physics_Client", st_kind[K_CLIENT], 50000);
	/* the sweep moves the player only when both traces are clear */
	floor_check ("a player that moved", st_moved, 3000);
	floor_check ("a touch on the sweep", st_qc, 2000);
#endif

	return finish ();
}
