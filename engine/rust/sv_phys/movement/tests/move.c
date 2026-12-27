/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Movetype and frame dispatch. Only the generator needs the C static
 * function wrappers: replay uses the production exports directly. */
#include "engine.h"
#include "world.h"

#ifdef GENERATOR
#define SV_Physics_None cw_SV_Physics_None
#define SV_Physics_Noclip cw_SV_Physics_Noclip
#define SV_CheckWaterTransition cw_SV_CheckWaterTransition
#define SV_Physics_Step cw_SV_Physics_Step
#define SV_RunEntity cw_SV_RunEntity
#endif
void		SV_Physics_None (edict_t *ent);
void		SV_Physics_Noclip (edict_t *ent);
void		SV_CheckWaterTransition (edict_t *ent);
void		SV_Physics_Step (edict_t *ent);
#ifdef SV_HW
void		SV_RunEntity (edict_t *ent);
#endif
#ifdef VM_CALLBACKS
int WorldLink_WalkPending (void);
#ifndef GENERATOR
#include "vm_disposition.h"
#ifdef SV_HW
int Phys_TryPhysicsHw (void);
#else
int Phys_TryPhysics (void);
#endif
int		Phys_TryPhysics_None (edict_t *ent);
#endif
#endif

/* ------------------------------------------------------------------------ */
/* the entities                                                             */
/* ------------------------------------------------------------------------ */

#define NSPARE	4	/* slots past sv.num_edicts, for the stub's spawn () */

static int is_brush (const edict_t *e)
{
	return e->v.solid == SOLID_BSP;
}

static void gen_mover (edict_t *e, int i)
{
	static const int	mts[] = { MOVETYPE_NONE, MOVETYPE_NOCLIP, MOVETYPE_STEP, MOVETYPE_PUSHPULL,
					MOVETYPE_TOSS, MOVETYPE_BOUNCE, MOVETYPE_BOUNCEMISSILE, MOVETYPE_FLY,
					MOVETYPE_FLYMISSILE, MOVETYPE_SWIM, MOVETYPE_WALK, MOVETYPE_FOLLOW, MOVETYPE_TOSS };
	int	k;

	if (is_brush (e))
	{
		e->v.movetype = MOVETYPE_PUSH;
#ifdef VM_CALLBACKS
		e->v.blocked = 400 + i;
#endif
		for (k = 0; k < 3; k++)
			e->v.velocity[k] = chance (50) ? 0 : frand (-100, 100);
		e->v.ltime = chance (50) ? 0 : (float) sv.time;
	}
	else
	{
		e->v.movetype = (float) mts[rnd () % 13];
#ifndef SV_HW
		/* walk and follow are HexenWorld's: a Hexen II non-client with
		 * either is fatal, which the rare bad movetypes below cover */
		if (e->v.movetype == MOVETYPE_WALK || e->v.movetype == MOVETYPE_FOLLOW)
			e->v.movetype = MOVETYPE_TOSS;
#endif
		for (k = 0; k < 3; k++)
			e->v.velocity[k] = chance (15) ? 0 : frand (-400, 400);
		if (chance (30))
			e->v.velocity[2] = frand (-600, -100);
		/* falling onto a floor: landings, bounces, water transitions */
		if (chance (35))
		{
			place (e);
			e->v.velocity[2] = -frand (50, 400);
			if (chance (40))
				e->v.movetype = chance (50) ? MOVETYPE_BOUNCE : MOVETYPE_BOUNCEMISSILE;
			SV_LinkEdict (e, false);
		}
		/* a movetype the dispatch rejects: fatal (rare per entity: a world
		 * holding one forks every case).  Fractional ones too: Hexen II
		 * compares the float, so 4.5 is fatal there; HexenWorld switches on
		 * (int), so 4.5 is MOVETYPE_STEP */
		if ((rnd () % 1000) < 3)
		{
			static const float	bad[] = { 1, 2, 15, 99, 4.5f, 6.25f, 9.75f, -0.5f, 13.5f, 0.5f };
			e->v.movetype = bad[rnd () % 10];
			if (chance (10))
				e->v.movetype = NAN;
		}
	}
#ifndef SV_HW
	/* the client slots: SV_Physics runs them through SV_Physics_Client */
	if (i >= 1 && i <= svs.maxclients && !is_brush (e))
	{
		static const int	cm[] = { MOVETYPE_WALK, MOVETYPE_WALK, MOVETYPE_NONE, MOVETYPE_TOSS, MOVETYPE_FLY, MOVETYPE_NOCLIP };
		e->v.movetype = (float) cm[rnd () % 6];
	}
#endif
	for (k = 0; k < 3; k++)
		e->v.avelocity[k] = chance (60) ? 0 : frand (-200, 200);
	e->v.flags = (float) ((chance (40) ? FL_ONGROUND : 0) | (chance (20) ? FL_FLY : 0) | (chance (15) ? FL_SWIM : 0) |
			      (chance (40) ? FL_MONSTER : 0) | (chance (20) ? FL_MOVECHAIN_ANGLE : 0));
	e->v.nextthink = chance (40) ? 0 : (float) (sv.time + (chance (50) ? frand (-0.1f, 0.1f) : 0));
	e->v.think = chance (85) ? 800 + i : 0;
	e->v.touch = chance (40) ? 850 + i : 0;
	e->v.watertype = chance (30) ? 0 : (chance (50) ? CONTENTS_EMPTY : CONTENTS_WATER);
	e->v.waterlevel = (float) (rnd () % 4);
	e->v.movechain = 0;
	e->v.chainmoved = chance (50) ? 900 + i : 0;
#ifdef SV_HW
	e->v.lastruntime = chance (20) ? (float) realtime : 0;
#endif
	e->spawnwalk = 0;
	if (e->v.solid == SOLID_PHASE || chance (5))
		e->v.solid = SOLID_PHASE;
	if ((rnd () % 1000) < 1)
		e->v.velocity[rnd () % 3] = odd_value ();
	/* place () leaves an odd origin 2% of the time, which over 40 entities
	 * would fork most cases: keep one in six */
	for (k = 0; k < 3; k++)
		if ((!isfinite (e->v.origin[k]) || fabsf (e->v.origin[k]) > 1e9f) && !chance (15))
		{
			e->v.origin[k] = frand (-100, 100);
			SV_LinkEdict (e, false);
		}
}

/* movechains: a few entities each drag a chain of up to 12 others (the C
 * walks 10), and some chains loop back to the world early */
static void gen_chains (void)
{
	int	n = 1 + (int) (rnd () % 6), c;
	for (c = 0; c < n; c++)
	{
		int	head = 1 + (int) (rnd () % (NE - NSPARE - 1)), len = 1 + (int) (rnd () % 12), k, at = head;
		for (k = 0; k < len; k++)
		{
			int	next = 1 + (int) (rnd () % (NE - NSPARE - 1));
			edicts[at].v.movechain = (k == len - 1 && chance (50)) ? 0 : next * (int) sizeof (edict_t);
			at = next;
		}
	}
}


enum { K_NONE, K_NOCLIP, K_WATER, K_TOSS, K_STEP, K_PHYSICS, K_STARTFRAME, K_RUNENTITY, K_NEWMIS, NKINDS };
static const char *const kind_names[NKINDS] =
	{ "SV_Physics_None", "SV_Physics_Noclip", "SV_CheckWaterTransition", "SV_Physics_Toss",
	  "SV_Physics_Step", "SV_Physics", "SV_ProgStartFrame", "SV_RunEntity", "SV_RunNewmis" };

typedef struct
{
	int	kind;
	edict_t	*ent;
} call_t;

static long	st_kind[NKINDS], st_fatal, st_qc, st_sound, st_chainmoved, st_spawn_skipped, st_bounced, st_landed;
static long	st_tic_skip, st_lastrun_skip, st_newmis, st_frozen, st_retouch;
#include "records.h"

static int run_one (const call_t *c, state_t *s)
{
	(void) s;
	switch (c->kind)
	{
	case K_NONE: SV_Physics_None (c->ent); break;
	case K_NOCLIP: SV_Physics_Noclip (c->ent); break;
	case K_WATER: SV_CheckWaterTransition (c->ent); break;
	case K_TOSS: SV_Physics_Toss (c->ent); break;
	case K_STEP: SV_Physics_Step (c->ent); break;
#ifdef SV_HW
	case K_STARTFRAME: SV_ProgStartFrame (); break;
	case K_RUNENTITY: SV_RunEntity (c->ent); break;
	case K_NEWMIS: SV_RunNewmis (); break;
#endif
	default: SV_Physics (); break;
	}
	return 0;
}

static int has_odd (void)
{
	int	k, e;
	for (e = 0; e < NE; e++)
	{
		float	fmt = edicts[e].v.movetype;
		int	mt = isfinite (fmt) ? (int) fmt : -1;
		/* a fractional movetype: Hexen II's float compares reject it, so
		 * it is fatal there, and HexenWorld's (int) may not be; fork it */
		if (!edicts[e].free && isfinite (fmt) && fmt != (float) mt)
			return 1;
		/* a movetype the dispatch rejects as fatal: Hexen II has no walk
		 * (but for its clients) or follow branch, HexenWorld has both;
		 * Hexen II's clients go through SV_Physics_Client, which takes
		 * only none, walk, toss, bounce, fly, swim and noclip */
		int	bad = mt < 0 || mt > MOVETYPE_SWIM || mt == 1 || mt == 2;
#ifndef SV_HW
		if (e >= 1 && e <= svs.maxclients)
			bad = !(mt == MOVETYPE_NONE || mt == MOVETYPE_WALK || mt == MOVETYPE_TOSS || mt == MOVETYPE_BOUNCE ||
				mt == MOVETYPE_FLY || mt == MOVETYPE_SWIM || mt == MOVETYPE_NOCLIP);
		else
			bad = bad || mt == MOVETYPE_WALK || mt == MOVETYPE_FOLLOW;
#endif
		if (!edicts[e].free && bad)
			return 1;
		for (k = 0; k < 3; k++)
			if (odd (edicts[e].v.velocity[k]) || odd (edicts[e].v.origin[k]) || odd (edicts[e].v.avelocity[k]) ||
			    odd (edicts[e].v.absmin[k]) || odd (edicts[e].v.absmax[k]))
				return 1;
	}
	return 0;
}

static long n_physics;
#ifdef SV_HW
/* Mirror old_time to generate exact sv_mintic boundaries. */
static double	h_old_time;
#endif

/* the gravity this world was given, which is SV_Physics_Step's threshold */
static float gravity_now (void)
{
#ifdef SV_HW
	return movevars.gravity;
#else
	return sv_gravity.value;
#endif
}

static void gen_call (call_t *c)
{
	int	k;

	memset (c, 0, sizeof (*c));
	c->kind = (int) (rnd () % NKINDS);
#ifndef SV_HW
	if (c->kind >= K_STARTFRAME)
		c->kind = K_PHYSICS;
#endif
	/* realtime first: lastruntime is set from it, for SV_RunEntity's
	 * once-per-realtime test */
	realtime = chance (50) ? sv.time + frand (0, 0.2f) : realtime + (chance (50) ? 0.02 : frand (0, 0.15f));
#ifdef SV_HW
	/* exactly sv_mintic since the last frame: the `<' edge */
	if (chance (10))
		realtime = h_old_time + (double) sv_mintic.value;
#endif
#ifndef SV_HW
	svs.maxclients = 1 + (int) (rnd () % 3);
#endif
	/* the spares, free and unlinked, past sv.num_edicts */
	for (k = NE - NSPARE; k < NE; k++)
	{
		if (edicts[k].area.prev)
			SV_UnlinkEdict (&edicts[k]);
		edicts[k].free = true;
	}
	sv.num_edicts = NE - NSPARE;
#ifndef SV_HW
	/* the client slots are players, never brushes */
	for (k = 1; k <= svs.maxclients; k++)
		if (is_brush (&edicts[k]))
		{
			edicts[k].v.solid = SOLID_SLIDEBOX;
			edicts[k].v.modelindex = 0;
			edicts[k].v.movetype = MOVETYPE_WALK;
			SV_LinkEdict (&edicts[k], false);
		}
#endif
	for (k = 0; k < NE - NSPARE; k++)
		if (!edicts[k].free && k > 0)
			gen_mover (&edicts[k], k);
	gen_chains ();
	c->ent = &edicts[1 + (int) (rnd () % (NE - NSPARE - 1))];
	c->ent->free = false;
	/* a phased bouncing missile fired at a brush entity flagged FL_MONSTER:
	 * SV_PushEntity's MOVE_PHASE still clips SOLID_BSP, so the trace ends
	 * on the "monster", and SV_Physics_Toss returns without bouncing */
	if (chance (6))
	{
		int	b;
		for (b = 1; b < NE - NSPARE; b++)
			if (is_brush (&edicts[b]) && &edicts[b] != c->ent)
				break;
		if (b < NE - NSPARE && !is_brush (c->ent))
		{
			edict_t	*br = &edicts[b];
			br->v.flags = (float) ((int) br->v.flags | FL_MONSTER);
			c->ent->v.solid = SOLID_PHASE;
			c->ent->v.movetype = MOVETYPE_BOUNCEMISSILE;
			c->ent->v.flags = 0;
			c->ent->v.nextthink = 0;
			for (k = 0; k < 2; k++)
				c->ent->v.origin[k] = (br->v.absmin[k] + br->v.absmax[k]) * 0.5f;
			c->ent->v.origin[2] = br->v.absmin[2] - 8;
			VectorSet (c->ent->v.velocity, 0, 0, 3000);
			SV_LinkEdict (c->ent, false);
			c->kind = K_TOSS;
		}
	}
#ifndef SV_HW
	/* sv_freezenonclients with fewer edicts than the clients' cap: the
	 * walk stops at what is allocated */
	if (chance (4))
	{
		sv_freezenonclients.integer = 1;
		sv.num_edicts = 1 + (int) (rnd () % 3);
		c->kind = K_PHYSICS;
	}
#endif
	/* edges, on the entity run:
	 *   - SV_Physics_Step's landing sound threshold: velocity[2] exactly at
	 *     gravity*-0.1, where float and double rounding part;
	 *   - SV_Physics_Toss's bounce stop: a bounce leaving the floor at just
	 *     over 60;
	 *   - its `normal[2] > 0.7': a slope of normal z 0.705 under it */
	if (chance (8) && !is_brush (c->ent))
	{
		switch (rnd () % 3)
		{
		case 0:
		{
			float	t = (float) ((double) gravity_now () * -0.1);
			place (c->ent);	/* over a floor, so it lands and the sound plays */
			c->ent->v.origin[2] += 0.5f;
			SV_LinkEdict (c->ent, false);
			c->ent->v.movetype = MOVETYPE_STEP;
			c->ent->v.flags = 0;
			/* t is the double threshold rounded to float; tf the float
			 * product, which lands on the other side of the double one
			 * whenever the two roundings disagree */
			float	tf = gravity_now () * -0.1f;
			switch (rnd () % 4)
			{
			case 0: c->ent->v.velocity[2] = t; break;
			case 1: c->ent->v.velocity[2] = tf; break;
			case 2: c->ent->v.velocity[2] = nextafterf (t, 0); break;
			default: c->ent->v.velocity[2] = nextafterf (t, -1000); break;
			}
			c->kind = K_STEP;
			break;
		}
		case 1:
			place (c->ent);
			c->ent->v.movetype = MOVETYPE_BOUNCE;
			c->ent->v.flags = 0;
			c->ent->v.nextthink = 0;
			c->ent->v.solid = SOLID_BBOX;
			/* -40.5 after this frame's gravity; 1.5 backoff off a floor
			 * leaves 60.75, which bounces under `< 60' but not `< 61' */
			c->ent->v.velocity[2] = frand (-40.67f, -40.0f) * 3.0f + gravity_now () * (float) host_frametime;
			c->ent->v.velocity[0] = c->ent->v.velocity[1] = 0;
			c->ent->v.origin[2] += 1;
			SV_LinkEdict (c->ent, false);
			c->kind = K_TOSS;
			break;
		default:
		{
			/* a slope through the origin, normal (0.709, 0, 0.705) */
			int	h;
			memset (&planes[1][0], 0, sizeof (mplane_t));
			planes[1][0].normal[0] = 0.70920376f;
			planes[1][0].normal[2] = 0.705f;
			planes[1][0].type = 3;
			clipnodes[1][0][0].planenum = 0;
			clipnodes[1][0][0].children[0] = CONTENTS_EMPTY;
			clipnodes[1][0][0].children[1] = CONTENTS_SOLID;
			for (h = 0; h < MAX_MAP_HULLS; h++)
			{
				models[1].hulls[h].clipnodes = clipnodes[1][0];
				models[1].hulls[h].planes = planes[1];
				models[1].hulls[h].firstclipnode = 0;
				models[1].hulls[h].lastclipnode = 0;
			}
			VectorSet (c->ent->v.origin, 0, 0, 4);
			VectorSet (c->ent->v.velocity, 0, 0, -400);
			c->ent->v.movetype = chance (50) ? MOVETYPE_TOSS : MOVETYPE_BOUNCE;
			c->ent->v.flags = 0;
			c->ent->v.nextthink = 0;
			c->ent->v.solid = SOLID_BBOX;
			SV_LinkEdict (c->ent, false);
			c->kind = K_TOSS;
			break;
		}
		}
	}
	/* the dispatch's fatal, directly: the entity run has a bad movetype */
	if (chance (2) && !is_brush (c->ent))
	{
		c->ent->v.movetype = chance (50) ? 1 : 99;
		c->kind = chance (50) ? K_PHYSICS : K_RUNENTITY;
#ifndef SV_HW
		c->kind = K_PHYSICS;
#endif
	}
	/* stamped by this walk, which is the next one: skipped unless a client */
	for (k = 1; k < NE - NSPARE; k++)
		if (chance (5))
			edicts[k].spawnwalk = (int) ((n_physics + 1) & 0x7fffffff);
	g.force_retouch = chance (35) ? (float) (1 + rnd () % 3) : 0;
	/* (sv_freezenonclients is drawn below, unless the cap case above set it) */
	g.newmis = chance (30) ? (int) (rnd () % NE) * (int) sizeof (edict_t) : 0;
#ifndef SV_HW
	if (!(sv_freezenonclients.integer && sv.num_edicts < 4))
		sv_freezenonclients.integer = chance (10);
	/* Quake's own gamecode or none: the water transition's sound (#997) */
	progs = chance (50) ? &quake_progs : NULL;
#endif
}

#ifdef VM_CALLBACKS
/* Freeze the first whole frame reaching each VM route and the log prefix
 * before that call. Replay cancels a fork of exactly that pre-frame world,
 * leaving the parent's private walk counter and HW tic clock untouched. */
enum route { START, THINK, IMPACT, LINK, BLOCKED, CHAIN,
#ifndef SV_HW
	PRE, POST,
#endif
	ROUTES };
static const char *const routes[ROUTES] = {
	"StartFrame", "think", "impact", "trigger", "blocked", "chainmoved",
#ifndef SV_HW
	"PlayerPreThink", "PlayerPostThink",
#endif
};
static unsigned reached;
static int recording;

static int route (const char *name)
{
	if (!strcmp (name, "touch"))
		return WorldLink_WalkPending () ? LINK : IMPACT;
	if (!strncmp (name, "think in ", 9))
		return THINK;
	for (int i = 0; i < ROUTES; ++i)
		if (!strcmp (name, routes[i]))
			return i;
	return -1;
}

static void observe_callback (const char *name)
{
	if (recording)
	{
		int r = route (name);
		if (r >= 0 && !(reached & (1u << r)))
		{
			reached |= 1u << r;
			printf ("route %d %ld %zu %016llx %s\n", r, n_cases, dbg_len,
				(unsigned long long) fold (BASIS, dbg, dbg_len), routes[r]);
		}
	}
}

#ifndef GENERATOR
static struct {
	long frame;
	size_t len;
	unsigned long long hash;
} cancel[ROUTES];
static int inject = -1, failed;
static unsigned covered;
static state_t stopped;

static void load_routes (int argc, char **argv)
{
	if (argc != ROUTES + 1) abort ();
	for (int i = 1; i < argc; ++i)
	{
		int r;
		long frame;
		size_t len;
		unsigned long long hash;
		if (sscanf (argv[i], "route %d %ld %zu %llx", &r, &frame, &len, &hash) != 4 ||
		    r < 0 || r >= ROUTES || cancel[r].frame) abort ();
		cancel[r].frame = frame;
		cancel[r].len = len;
		cancel[r].hash = hash;
	}
}

static int cancel_callback (const char *name)
{
	if (inject < 0) return 0;
	if (failed) abort (); /* no second callback, even of another kind */
	if (route (name) != inject) return 0;
	if (dbg_len != cancel[inject].len || fold (BASIS, dbg, dbg_len) != cancel[inject].hash)
		abort ();
	save (&stopped, 0);
	failed = 1;
	return 1;
}

static void replay_failures (void)
{
	for (int r = 0; r < ROUTES; ++r)
	{
		unsigned bit = 1u << r;
		if (cancel[r].frame != n_cases) continue;
		pid_t child = fork ();
		int status;
		if (child == 0)
		{
			inject = r;
#ifdef SV_HW
			int cancelled = Phys_TryPhysicsHw ();
#else
			int cancelled = Phys_TryPhysics ();
			stopped.walk = 0; /* only the frame-owned guard is released */
#endif
			save (&after, 0);
			if (!cancelled || !failed || WorldLink_WalkPending () ||
			    memcmp (&after, &stopped, sizeof (stopped)))
				_exit (2);
			VM_CheckDisposition (routes[r]);
#ifndef SV_HW
			/* The next listen tick starts in a fresh world, not halfway
			 * through this walk. Reuse the pre-frame fixture as that world. */
			inject = -1;
			restore (&before);
			sv_physics_walk = 0;
			g.force_retouch = 2;
			sv.num_edicts = 0;
			if (Phys_TryPhysics () || sv_physics_walk || g.force_retouch != 1 ||
			    n_qc != before.qc + 1) _exit (3);
#endif
			_exit (0);
		}
		if (child < 0 || waitpid (child, &status, 0) != child ||
		    !WIFEXITED (status) || WEXITSTATUS (status))
			report (n_cases, "frame cancellation", routes[r]);
		covered |= bit;
	}
}
#endif
#endif

static void sample (void)
{
	call_t c;

	n_cases++;
	gen_call (&c);
	g.self = (int) (rnd () % NE) * (int) sizeof (edict_t);
	g.other = (int) (rnd () % NE) * (int) sizeof (edict_t);
	g.time = frand (0, 10);
	dbg_len = 0;
	dbg[0] = 0;
	st_kind[c.kind]++;
	if (has_odd ())
	{
		run_child (&c);
		return;
	}
	save (&before, 0);
#ifdef VM_CALLBACKS
#ifndef GENERATOR
	if (c.kind == K_PHYSICS) replay_failures ();
#endif
	recording = c.kind == K_PHYSICS;
#endif
	run_one (&c, &after);
	save (&after, 0);
#ifdef VM_CALLBACKS
	recording = 0;
#endif
	if (c.kind == K_WATER && (before.qc != after.qc ||
	    memcmp (before.edicts[c.ent - edicts].v.origin, c.ent->v.origin, sizeof (vec3_t))))
		report (n_cases, "water transition", "ran QuakeC or moved the entity");
	if (c.kind == K_PHYSICS)
	{
		n_physics++;
		float retouch = before.g.force_retouch;
#ifdef SV_HW
		if (realtime - h_old_time < sv_mintic.value)
		{
			if (before.qc != after.qc || retouch != g.force_retouch)
				report (n_cases, "tic skip", "processed a short frame");
		}
		else
		{
			if (after.host_frametime >= sv_mintic.value || before.host_frametime != after.host_frametime)
				h_old_time = realtime;
			if (g.force_retouch != retouch - (retouch != 0))
				report (n_cases, "retouch", "expected a single countdown");
		}
#else
		double elapsed = sv_freezenonclients.integer ? 0 : before.host_frametime;
		if (sv_physics_walk || sv.time != before.sv_time + elapsed || g.force_retouch != retouch - (retouch != 0))
			report (n_cases, "frame", "walk guard, server clock or retouch countdown");
#endif
	}
	canon_state (&after);
	if (after.qc != before.qc) st_qc++;
	if (strstr (after.dbg, "SOUND")) st_sound++;
	if (strstr (after.dbg, "chainmoved")) st_chainmoved++;
	if (after.g.force_retouch != before.g.force_retouch) st_retouch++;
	if (c.kind == K_TOSS || c.kind == K_STEP)
	{
		int	k = (int) (c.ent - edicts);
		if (((int) after.edicts[k].v.flags & FL_ONGROUND) && !((int) before.edicts[k].v.flags & FL_ONGROUND))
			st_landed++;
		if ((before.edicts[k].v.movetype == MOVETYPE_BOUNCE || before.edicts[k].v.movetype == MOVETYPE_BOUNCEMISSILE) &&
		    after.edicts[k].v.velocity[2] * before.edicts[k].v.velocity[2] < 0)
			st_bounced++;
	}
	if (c.kind == K_PHYSICS || c.kind == K_RUNENTITY)
	{
		int	k;
		for (k = 1; k < NE - NSPARE; k++)
		{
			if (before.edicts[k].spawnwalk && !before.edicts[k].free &&
			    memcmp (&before.edicts[k].v, &after.edicts[k].v, sizeof (entvars_t)) == 0)
				st_spawn_skipped++;
			if (((int) after.edicts[k].v.flags & FL_ONGROUND) && !((int) before.edicts[k].v.flags & FL_ONGROUND))
				st_landed++;
			if ((before.edicts[k].v.movetype == MOVETYPE_BOUNCE || before.edicts[k].v.movetype == MOVETYPE_BOUNCEMISSILE) &&
			    after.edicts[k].v.velocity[2] * before.edicts[k].v.velocity[2] < 0)
				st_bounced++;
		}
	}
#ifdef SV_HW
	if (c.kind == K_PHYSICS && after.qc == before.qc)
		st_tic_skip++;
	if (c.kind == K_RUNENTITY && memcmp (&before.edicts[c.ent - edicts], &after.edicts[c.ent - edicts], sizeof (edict_t)) == 0)
		st_lastrun_skip++;
	if (c.kind == K_NEWMIS && before.g.newmis)
		st_newmis++;
#else
	if (c.kind == K_PHYSICS && sv_freezenonclients.integer)
		st_frozen++;
#endif
	record (&c, digest (&after));
}

#if defined(VM_CALLBACKS) && !defined(GENERATOR)
static void cancellation_case (void)
{
	edict_t	*ent = &edicts[1];
	int	ret;

	memset (ent, 0, sizeof (*ent));
	ent->v.think = 777;
	ent->v.nextthink = 1.0;
	sv.time = 0.0;
	host_frametime = 1.0;
	fail_func = 777;
	attempts = 0;
	ret = Phys_TryPhysics_None (ent);
	if (ret != 1 || attempts != 1)
		report (n_cases, "movetype cancellation", "continued after failed think");
	fail_func = 0;
}
#endif

int main (int argc, char **argv)
{
	int iw, k;
#if defined(VM_CALLBACKS) && !defined(GENERATOR)
	load_routes (argc, argv);
#endif

	if (Phys_TargetFacts.v_movechain != offsetof (entvars_t, movechain) ||
	    Phys_TargetFacts.edict_spawnwalk != offsetof (edict_t, spawnwalk) ||
	    Phys_TargetFacts.fl_movechain_angle != FL_MOVECHAIN_ANGLE)
	{
		fprintf (stderr, "harness bug: the target shims are not this build's\n");
		return 2;
	}
	/* Pin the gamecode-specific water sound independently (#997). */
#ifndef SV_HW
	progs = &quake_progs;
	if (strcmp (Phys_WaterSound (), "quake:misc/h2ohit1.wav"))
	{
		fprintf (stderr, "FAIL: Quake's gamecode must hear its own misc/h2ohit1.wav\n");
		return 1;
	}
	progs = NULL;
#endif
	if (strcmp (Phys_WaterSound (), "misc/hith2o.wav"))
	{
		fprintf (stderr, "FAIL: Hexen II's gamecode must hear misc/hith2o.wav\n");
		return 1;
	}
	sv_globals.self = &g.self;
	sv_globals.other = &g.other;
	sv_globals.world = &g.world;
	sv_globals.time = &g.time;
	sv_globals.force_retouch = &g.force_retouch;
	sv_globals.StartFrame = &g.startframe;
	g.startframe = 990;
	sv_maxvelocity.value = 2000;
#ifdef SV_HW
	movevars.gravity = 800;
	sv_globals.frametime = &g.frametime;
	sv_globals.newmis = &g.newmis;
#else
	sv_gravity.value = 800;
	sv_globals.PlayerPreThink = &g.prethink;
	sv_globals.PlayerPostThink = &g.postthink;
	g.prethink = 700;
	g.postthink = 701;
	svs.clients = clients;
	svs.maxclients = 2;
	for (k = 0; k < NCLIENTS_HARNESS; k++)
		clients[k].active = k < 2;
#endif

	for (iw = 0; iw < 2500; iw++)
	{
		gen_world ();
		corner = chance (12);
		if (corner)
			gen_corner ();
		gen_edicts ();
		host_frametime = chance (60) ? 1.0 / 72 : (chance (50) ? 0.05 : (double) frand (0.001f, 0.1f));
		sv.time = chance (50) ? 1.0 + iw * 0.1 : (double) frand (0, 100);
		sv_player = &edicts[1];
		/* gravity other than 800 too: where gravity*-0.1 rounds differently
		 * in float and in double */
		{
			float	gr = chance (50) ? 800 : frand (100, 1600);
#ifdef SV_HW
			movevars.gravity = gr;
#else
			sv_gravity.value = gr;
#endif
		}
		for (k = 0; k < 24; k++)
			sample ();
	}

	printf ("outcomes: calls:");
	for (k = 0; k < NKINDS; k++)
		printf (" %s %ld", kind_names[k], st_kind[k]);
	printf ("\n          QuakeC calls in %ld cases, sounds %ld, chainmoved %ld, spawn-walk skips %ld\n"
		"          landed %ld, bounced %ld, force_retouch counted down %ld; forked %ld, fatal %ld\n"
		"          HexenWorld tic skips %ld, lastruntime skips %ld, newmis %ld; Hexen II frozen frames %ld\n",
		st_qc, st_sound, st_chainmoved, st_spawn_skipped, st_landed, st_bounced, st_retouch,
		n_forked, st_fatal, st_tic_skip, st_lastrun_skip, st_newmis, st_frozen);

	floor_check ("a QuakeC call", st_qc, 8000);
	floor_check ("a water sound", st_sound, 500);
	floor_check ("a chainmoved call", st_chainmoved, 500);
	floor_check ("a landing", st_landed, 300);
	floor_check ("a bounce", st_bounced, 150);
	floor_check ("a force_retouch countdown", st_retouch, 200);
	floor_check ("the bad-movetype fatal", st_fatal, 200);
	floor_check ("an SV_Physics frame", st_kind[K_PHYSICS], 5000);
#ifdef SV_HW
	floor_check ("an sv_mintic skip", st_tic_skip, 200);
	floor_check ("a lastruntime skip", st_lastrun_skip, 100);
	floor_check ("a newmis run", st_newmis, 500);
#else
	floor_check ("a frozen frame", st_frozen, 300);
	floor_check ("a spawn-walk skip", st_spawn_skipped, 200);
#endif

#ifdef VM_CALLBACKS
	for (int r = 0; r < ROUTES; ++r)
		if (!(reached & (1u << r)))
			report (n_cases, "missing frame callback", routes[r]);
#ifndef GENERATOR
	cancellation_case ();
	for (int r = 0; r < ROUTES; ++r)
		if (!(covered & (1u << r)))
			report (n_cases, "missing frame cancellation", routes[r]);
#endif
#endif
	return finish ();
}
