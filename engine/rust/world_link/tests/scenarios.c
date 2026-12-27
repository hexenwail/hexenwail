/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Seeded area-tree scenarios. Link either the C original (GENERATE) or
 * the production Rust archive, always with the target's real world_target.c.
 * SV_ClearWorld and a sequence of moves, links and unlinks yield:
 *   - every entity, links, abs boxes and leaf lists included;
 *   - all of sv_areanodes;
 *   - sv_globals' self, other and time;
 *   - every call into QuakeC (function, self, other, time, name) in order,
 *     and every console line.
 *
 * PR_ExecuteProgram here stands in for QuakeC, and does what QuakeC may:
 * from a seeded decision it unlinks the toucher or another entity, moves and
 * relinks one, frees one, or relinks one touching triggers itself and then
 * unlinks another -- the nested case where the inner walk takes over
 * sv_link_next, and the outer walk can then meet a NULL link.  The decision
 * depends only on the scenario's seed and the call's position.
 *
 * Each scenario runs in a forked child under a
 * timer, its end state piped back.  That is not caution for its own sake:
 * when QuakeC relinks the entity a walk will visit next into another node,
 * the walk follows the stale lnext into that node's circular list, reads
 * area-node memory as if it were an entity (EDICT_FROM_AREA of a list head),
 * and never reaches its own head again.  The C hangs or crashes there, and
 * it is undefined behaviour, so such a scenario is counted, not compared;
 * a ceiling on how many keeps the fixture meaningful. Only the generator
 * may designate these cases. Every other walk must return on replay.
 *
 * The generator keeps the same lower-level Rust callees as before:
 * ClearLink, RemoveLink, InsertLinkBefore, BoxOnPlaneSide and SV_InitBoxHull.
 *
 * The C original is built once, as plain IEEE C: these functions only add,
 * subtract and compare floats, which -ffast-math reads the same way for
 * finite values, and the inputs here are finite.  The coverage build
 * requires every line of the original to run.
 */

#include "quakedef.h"
#ifdef VM_CALLBACKS
#include "callback_test.h"
#endif
#include "world_target.h"

#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "records.h"

#ifdef GENERATE
extern link_t **sv_link_next;
#else
extern int	WorldLink_WalkPending (void);	/* the Rust's sv_link_next, set or not */
extern size_t	WorldAreaNodes_len (void);
#endif

/* the engine's storage */
server_t	sv;
sv_globals_t	sv_globals;
areanode_t	sv_areanodes[AREA_NODES];

static int	g_self, g_other;
static float	g_time;

/* ------------------------------------------------------------------------ */

static uint64_t	rng = 0x5851f42d4c957f2dULL;

static uint32_t rnd (void)
{
	rng ^= rng >> 12;
	rng ^= rng << 25;
	rng ^= rng >> 27;
	return (uint32_t) ((rng * 0x2545f4914f6cdd1dULL) >> 32);
}

static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static float frand (float lo, float hi)	{ return lo + (hi - lo) * ((float) rnd () / 4294967296.0f); }

static uint32_t mix (uint64_t a, uint64_t b)
{
	uint64_t	x = a * 0x9e3779b97f4a7c15ULL ^ (b + 0x632be59bd9b4e019ULL);
	x ^= x >> 31; x *= 0xbf58476d1ce4e5b9ULL; x ^= x >> 29;
	return (uint32_t) x;
}

/* ------------------------------------------------------------------------ */
/* the world                                                                */
/* ------------------------------------------------------------------------ */

#define NE		16
#define MAXNODES	128
#define MAXLEAFS	(MAXNODES + 2)

static edict_t	edicts[NE];
static qmodel_t	worldmodel;
static mnode_t	nodes[MAXNODES];
static mleaf_t	leafs[MAXLEAFS];
static mplane_t	planes[MAXNODES];
static int	nnodes, nleafs;

static mnode_t *gen_bsp (int depth, int maxdepth)
{
	mnode_t		*n;
	mplane_t	*p;

	if (depth >= maxdepth || nnodes >= MAXNODES || nleafs >= MAXLEAFS - 1 || (depth > 1 && chance (20)))
	{
		mleaf_t	*l = &leafs[nleafs++];
		static const int	c[] = { CONTENTS_EMPTY, CONTENTS_EMPTY, CONTENTS_EMPTY,
						CONTENTS_SOLID, CONTENTS_WATER, CONTENTS_SLIME };
		l->contents = c[rnd () % 6];
		return (mnode_t *) l;
	}
	n = &nodes[nnodes];
	p = &planes[nnodes];
	nnodes++;
	memset (p, 0, sizeof (*p));
	if (chance (75))
	{
		p->type = (byte) (rnd () % 3);
		p->normal[p->type] = 1;
		/* integer half the time, so a box edge can sit exactly on it */
		p->dist = chance (50) ? (float) ((int) (rnd () % 257) - 128) : frand (-2048, 2048);
	}
	else
	{
		p->normal[0] = frand (-1, 1); p->normal[1] = frand (-1, 1); p->normal[2] = frand (-1, 1);
		{
			float	l = sqrtf (p->normal[0] * p->normal[0] + p->normal[1] * p->normal[1] + p->normal[2] * p->normal[2]);
			if (l == 0) { p->normal[0] = 1; l = 1; }
			p->normal[0] /= l; p->normal[1] /= l; p->normal[2] /= l;
		}
		p->type = (byte) (3 + rnd () % 3);
		p->dist = frand (-1024, 1024);
	}
	p->signbits = (byte) ((p->normal[0] < 0) | ((p->normal[1] < 0) << 1) | ((p->normal[2] < 0) << 2));
	n->contents = 0;
	n->plane = p;
	n->children[0] = gen_bsp (depth + 1, maxdepth);
	n->children[1] = gen_bsp (depth + 1, maxdepth);
	return n;
}

static void gen_world (void)
{
	int	i;
	memset (nodes, 0, sizeof (nodes));
	memset (leafs, 0, sizeof (leafs));
	memset (&worldmodel, 0, sizeof (worldmodel));
	nnodes = 0;
	nleafs = 1;			/* leaf 0 is the generic solid leaf */
	leafs[0].contents = CONTENTS_SOLID;
	worldmodel.nodes = gen_bsp (0, chance (30) ? 8 : 5);
	worldmodel.leafs = leafs;
	for (i = 0; i < 3; i++)
	{
		worldmodel.mins[i] = -frand (256, 4096);
		worldmodel.maxs[i] = frand (256, 4096);
	}
	if (chance (30))
	{
		/* square in x and y: the area tree's axis choice is a tie */
		worldmodel.mins[1] = worldmodel.mins[0];
		worldmodel.maxs[1] = worldmodel.maxs[0];
	}
	memset (&sv, 0, sizeof (sv));
	sv.worldmodel = &worldmodel;
	sv.edicts = edicts;
	sv.time = frand (0, 1000);
	sv_globals.self = &g_self;
	sv_globals.other = &g_other;
	sv_globals.time = &g_time;
	g_self = g_other = 0;
	g_time = 0;
}

static void gen_edict (int i)
{
	edict_t	*e = &edicts[i];
	int	k;

	memset (e, 0, sizeof (*e));
	e->free = chance (8);
	/* NOT, TRIGGER, BBOX, SLIDEBOX, BSP -- triggers often, so walks find work */
	e->v.solid = chance (45) ? SOLID_TRIGGER : (float) (rnd () % 5);
	e->v.touch = chance (70) ? 100 + i : 0;
	e->v.modelindex = chance (20) ? 0 : (float) (1 + rnd () % 3);
	e->v.flags = (float) ((chance (25) ? FL_ITEM : 0) | (chance (30) ? FL_MONSTER : 0));
	if (chance (3))
		e->v.flags = chance (50) ? 3e9f : -3e9f;
	for (k = 0; k < 3; k++)
	{
		float	half = chance (10) ? frand (512, 3000) : frand (4, 64);
		/* mostly a crowd around the middle, where boxes overlap */
		e->v.origin[k] = chance (75) ? frand (-96, 96) : frand (-2000, 2000);
		e->v.mins[k] = -half;
		e->v.maxs[k] = half * frand (0.5f, 1.5f);
		if (chance (50))
		{
			/* integers, so boxes meet exactly at edges and planes */
			e->v.origin[k] = (float) (int) e->v.origin[k];
			e->v.mins[k] = (float) (int) e->v.mins[k];
			e->v.maxs[k] = (float) (int) e->v.maxs[k];
		}
		e->v.angles[k] = chance (20) ? frand (-180, 180) : 0;
	}
}

/* ------------------------------------------------------------------------ */
/* simulated QuakeC                                                        */
/* ------------------------------------------------------------------------ */

typedef struct
{
	int		fnum, self, other;
	uint32_t	time_bits;
	char		name[8];
} call_t;

#define MAXCALLS	400
static call_t	calls[MAXCALLS];
static int	ncalls, ndepth;
static uint64_t	scenario_seed;
static char	con_log[2048];
static size_t	con_len;

static long	st_calls, st_nested, st_nullink, st_leafcap, st_item, st_rotated, st_free, st_world;

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;
	int	n;
	if (con_len >= sizeof (con_log) - 64)
		return;
	n = snprintf (con_log + con_len, sizeof (con_log) - con_len, "[%u]", flags);
	con_len += (size_t) n;
	va_start (ap, fmt);
	n = vsnprintf (con_log + con_len, sizeof (con_log) - con_len, fmt, ap);
	va_end (ap);
	if (n > 0)
		con_len += (size_t) n;
	if (con_len >= sizeof (con_log))
		con_len = sizeof (con_log) - 1;
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: Sys_Error (%s)\n", error);
	abort ();
}

#ifdef WT_HW
FUNC_NORETURN void SV_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: SV_Error (%s)\n", error);
	abort ();
}
#endif

static void move_edict (edict_t *e, uint32_t h)
{
	e->v.origin[0] = (float) (int) (h % 257) - 128;
	e->v.origin[1] = (float) (int) ((h >> 12) % 257) - 128;
}

#ifdef VM_CALLBACKS
static func_t fail_func;
static int attempts;
int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	if (fail_func)
	{
		attempts++;
		if (fnum == fail_func)
			return 1;
	}
	PR_ExecuteProgram (fnum, name);
	return 0;
}
#endif

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	call_t		*c;
	uint32_t	h;
	edict_t		*a, *b;

	if (ncalls >= MAXCALLS)
		return;			/* bound reentrant calls */
	c = &calls[ncalls++];
	c->fnum = fnum;
	c->self = *sv_globals.self;
	c->other = *sv_globals.other;
	memcpy (&c->time_bits, sv_globals.time, sizeof (float));
	snprintf (c->name, sizeof (c->name), "%s", funcname);

	h = mix (scenario_seed, (uint64_t) ncalls);
	a = &edicts[1 + h % (NE - 1)];
	b = &edicts[1 + (h >> 8) % (NE - 1)];
	switch ((h >> 16) % 100)
	{
	case 0 ... 14:		/* the toucher removes itself */
		SV_UnlinkEdict ((edict_t *) ((byte *) sv.edicts + *sv_globals.self));
		break;
	case 15 ... 24:		/* another entity goes */
		SV_UnlinkEdict (a);
		break;
	case 25 ... 31:		/* one moves */
		move_edict (a, h);
		SV_LinkEdict (a, false);
		break;
	case 32 ... 49:		/* one moves and touches, then another goes */
		if (ndepth == 0)
		{
			ndepth++;
			move_edict (a, h);
			SV_LinkEdict (a, true);
			SV_UnlinkEdict (b);
			ndepth--;
			st_nested++;
		}
		break;
	case 50 ... 53:		/* one is removed */
		a->free = true;
		SV_UnlinkEdict (a);
		break;
	case 54 ... 59:		/* one changes solid in place, as QuakeC does (self.solid =
				 * SOLID_NOT in a touch), without relinking: a trigger list
				 * then holds an entity that is no longer a trigger */
		a->v.solid = (h >> 24) & 1 ? SOLID_NOT : SOLID_BBOX;
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------------ */

typedef struct
{
	int		e;
	int		kind;		/* 0 link, 1 link + touch, 2 unlink, 3 move + link + touch */
	uint32_t	h;
} op_t;

#define MAXOPS	48

static long	n_scen, n_fail, n_compared;
#ifdef GENERATE
static long	st_ub_hung, st_ub_crashed;
#endif

static void report (long id, const char *what)
{
	n_fail++;
	if (n_fail <= 12)
		fprintf (stderr, "MISMATCH scenario #%ld: %s\n", id, what);
}

typedef struct
{
	uint64_t	hash;
	long		st[6];
	int		ncalls, null_link, link_next_set;
} state_t;

/* Pointers are the only ASLR-dependent bytes. Encode null, edict links
 * and node list heads in disjoint ranges. Check both directions while
 * the original addresses are still meaningful in the child. */
static void record_pointer (link_t *p)
{
	uintptr_t e = (uintptr_t) p - (uintptr_t) edicts;
	uintptr_t n = (uintptr_t) p - (uintptr_t) sv_areanodes;
	if (!p)
		number (0);
	else if (e < sizeof (edicts) && e % sizeof (edict_t) == offsetof (edict_t, area))
		number (1 + e);
	else if (n < sizeof (sv_areanodes) &&
		 (n % sizeof (areanode_t) == offsetof (areanode_t, trigger_edicts) ||
		  n % sizeof (areanode_t) == offsetof (areanode_t, solid_edicts)))
		number (1 + sizeof (edicts) + n);
	else
		abort ();
}

static void record_link (link_t *l)
{
	record_pointer (l->prev);
	record_pointer (l->next);
	if ((l->prev == NULL) != (l->next == NULL) ||
	    (l->prev && (l->prev->next != l || l->next->prev != l)))
		abort ();
}

static void save (state_t *out)
{
	int i, k;
	for (i = 0; i < NE; i++)
	{
		edict_t *e = &edicts[i];
		size_t tail = offsetof (edict_t, area) + sizeof (link_t);
		if (e->num_leafs < 0 || e->num_leafs > MAX_ENT_LEAFS)
			abort ();
		record (e, offsetof (edict_t, area));
		record_link (&e->area);
		record ((byte *) e + tail, sizeof (*e) - tail);
	}
	for (i = 0; i < AREA_NODES; i++)
	{
		areanode_t *a = &sv_areanodes[i];
		record (a, offsetof (areanode_t, children));
		for (k = 0; k < 2; k++)
			number (a->children[k] ? (int) (a->children[k] - sv_areanodes) : -1);
		record_link (&a->trigger_edicts);
		record_link (&a->solid_edicts);
	}
	number (g_self);
	number (g_other);
	record (&g_time, sizeof (g_time));
	number (ncalls);
	record (calls, sizeof (calls));
	record (con_log, con_len + 1);
	out->hash = digest;
	out->ncalls = ncalls;
	out->null_link = strstr (con_log, "encountered NULL link") != NULL;
}

static void run (const op_t *ops, int nops)
{
	int	i;
	SV_ClearWorld ();
	for (i = 0; i < nops; i++)
	{
		edict_t	*e = &edicts[ops[i].e];
		switch (ops[i].kind)
		{
		case 0: SV_LinkEdict (e, false); break;
		case 1: SV_LinkEdict (e, true); break;
		case 2: SV_UnlinkEdict (e); break;
		default: move_edict (e, ops[i].h); SV_LinkEdict (e, true); break;
		}
		if (e->num_leafs == MAX_ENT_LEAFS) st_leafcap++;
		if (!e->free && e != sv.edicts && ((int) e->v.flags & FL_ITEM)) st_item++;
		if (!e->free && e->v.solid == SOLID_BSP && (e->v.angles[0] || e->v.angles[1] || e->v.angles[2])) st_rotated++;
		if (e->free) st_free++;
		if (e == sv.edicts) st_world++;
	}
}

enum { RUN_OK, RUN_HUNG, RUN_CRASHED };

/* run() in a child; the end state comes back through a pipe */
static int run_child (const op_t *ops, int nops, state_t *out)
{
	int	fds[2], status;
	pid_t	pid;
	size_t	got = 0;
	ssize_t	n;

	if (pipe (fds) != 0) { perror ("pipe"); exit (2); }
	fflush (NULL);
	pid = fork ();
	if (pid < 0) { perror ("fork"); exit (2); }
	if (pid == 0)
	{
		struct itimerval	it;
		const char		*p;
		size_t			left;

		close (fds[0]);
		/* A scenario takes microseconds.  CPU time, not wall-clock (as the
		 * world_move harness does): a loaded CI runner must not turn a slow
		 * return into a hang -- the ITIMER_REAL pattern flaked sv_main_inv's
		 * harness.  SIGPROF's default action ends the child. */
		memset (&it, 0, sizeof (it));
		it.it_value.tv_sec = 2;
		setitimer (ITIMER_PROF, &it, NULL);
		run (ops, nops);
		memset (&it, 0, sizeof (it));
		setitimer (ITIMER_PROF, &it, NULL);
		save (out);
		/* The child's census is cumulative: it began with the parent's counts. */
		out->st[0] = st_leafcap; out->st[1] = st_item; out->st[2] = st_rotated;
		out->st[3] = st_free; out->st[4] = st_world; out->st[5] = st_nested;
#ifdef GENERATE
		out->link_next_set = sv_link_next != NULL;
#else
		out->link_next_set = WorldLink_WalkPending ();
#endif
		for (p = (const char *) out, left = sizeof (*out); left; )
		{
			n = write (fds[1], p, left);
			if (n <= 0) _exit (98);
			p += n; left -= (size_t) n;
		}
		exit (0);	/* exit, not _exit: the coverage build flushes its counts */
	}
	close (fds[1]);
	while (got < sizeof (*out) && (n = read (fds[0], (char *) out + got, sizeof (*out) - got)) > 0)
		got += (size_t) n;
	close (fds[0]);
	if (waitpid (pid, &status, 0) < 0) { perror ("waitpid"); exit (2); }
	if (WIFSIGNALED (status) && WTERMSIG (status) == SIGPROF)
		return RUN_HUNG;
	/* only a memory fault is the C's undefined walk; anything else (an
	 * abort from a harness stub, a short write) is the harness's own bug */
	if (WIFSIGNALED (status) && (WTERMSIG (status) == SIGSEGV || WTERMSIG (status) == SIGBUS))
		return RUN_CRASHED;
	if (!WIFEXITED (status) || WEXITSTATUS (status) != 0 || got != sizeof (*out))
	{
		fprintf (stderr, "harness bug: scenario %ld child ended with status %d\n", n_scen, status);
		exit (2);
	}
	return RUN_OK;
}

static void floor_check (const char *name, long have, long want)
{
	if (have < want)
	{
		fprintf (stderr, "COVERAGE: %s reached %ld time(s), floor %ld\n", name, have, want);
		n_fail++;
	}
}

#ifdef VM_CALLBACKS
static void cancellation_case (void)
{
	edict_t	*mover = &edicts[1], *first = &edicts[2], *later = &edicts[3];
	int	i;

	gen_world ();
	memset (edicts, 0, sizeof (edicts));
	mover->v.solid = SOLID_BBOX;
	mover->v.origin[0] = mover->v.origin[1] = mover->v.origin[2] = 0;
	mover->v.mins[0] = mover->v.mins[1] = mover->v.mins[2] = -8;
	mover->v.maxs[0] = mover->v.maxs[1] = mover->v.maxs[2] = 8;
	for (i = 0; i < 2; i++)
	{
		edict_t	*e = i ? later : first;
		e->v.solid = SOLID_TRIGGER;
		e->v.origin[0] = e->v.origin[1] = e->v.origin[2] = 0;
		e->v.mins[0] = e->v.mins[1] = e->v.mins[2] = -8;
		e->v.maxs[0] = e->v.maxs[1] = e->v.maxs[2] = 8;
		e->v.touch = 100 + i;
	}
	SV_ClearWorld ();
	SV_LinkEdict (first, false);
	SV_LinkEdict (later, false);
	fail_func = 100;
	attempts = 0;
	if (World_TryLinkEdict (mover, true) != 1 || attempts != 1 ||
	    WorldLink_WalkPending () != 0 ||
	    g_self != EDICT_TO_PROG (first) || g_other != EDICT_TO_PROG (mover))
		report (n_scen, "touch cancellation");
	fail_func = 0;
	attempts = 0;
	if (World_TryLinkEdict (mover, true) != 0 || WorldLink_WalkPending () != 0)
		report (n_scen, "touch recovery");
}
#endif

int main (int argc, char **argv)
{
	int	iw, i, nops;
	op_t	ops[MAXOPS];
	int next_undefined = 1;

	if (World_TargetFacts.edict_area != offsetof (edict_t, area) ||
	    World_TargetFacts.model_leafs != offsetof (qmodel_t, leafs) ||
	    World_TargetFacts.leaf_size != sizeof (mleaf_t) ||
#ifndef GENERATE
	    WorldAreaNodes_len () != AREA_NODES ||
#endif
	    (size_t) World_TargetFacts.area_nodes * sizeof (areanode_t) != sizeof (sv_areanodes))
	{
		fprintf (stderr, "harness bug: world_target.c is not this build's\n");
		return 2;
	}

	for (iw = 0; iw < 4000; iw++)
	{
		gen_world ();
		for (i = 0; i < NE; i++)
			gen_edict (i);
		nops = 8 + (int) (rnd () % (MAXOPS - 8));
		for (i = 0; i < nops; i++)
		{
			ops[i].e = chance (5) ? 0 : 1 + (int) (rnd () % (NE - 1));
			ops[i].kind = (int) (rnd () % 4);
			ops[i].h = rnd ();
		}
		scenario_seed = ((uint64_t) rnd () << 32) | rnd ();
		n_scen++;

		if (next_undefined < argc && atoi (argv[next_undefined]) == n_scen)
		{
			printf ("undefined %ld\n", n_scen);
			next_undefined++;
		}
		else
		{
			state_t end;
			int rc = run_child (ops, nops, &end);
			if (rc != RUN_OK)
			{
#ifdef GENERATE
				if (rc == RUN_HUNG) st_ub_hung++; else st_ub_crashed++;
				printf ("undefined %ld\n", n_scen);
#else
				report (n_scen, rc == RUN_HUNG ? "Rust hung" : "Rust crashed");
				return 1;
#endif
			}
			else
			{
				n_compared++;
				st_leafcap = end.st[0]; st_item = end.st[1]; st_rotated = end.st[2];
				st_free = end.st[3]; st_world = end.st[4]; st_nested = end.st[5];
				st_calls += end.ncalls;
				st_nullink += end.null_link;
				if (end.link_next_set)
					report (n_scen, "left sv_link_next set");
				digest = end.hash;
			}
		}
		if (n_scen % 32 == 0)
			block (n_scen);
	}

	if (next_undefined != argc)
		return 2;
#ifdef GENERATE
	fprintf (stderr, "undefined in the C, not compared: %ld hung, %ld crashed (of %ld scenarios)\n",
		st_ub_hung, st_ub_crashed, n_scen);
#else
	fprintf (stderr, "undefined in the C, not compared: %ld scenarios\n", n_scen - n_compared);
#endif
	fprintf (stderr, "outcomes: %ld scenarios, %ld QuakeC touch calls (%ld nested walks), %ld NULL-link walks,\n"
		"          %ld links capped at MAX_ENT_LEAFS, %ld FL_ITEM boxes, %ld rotated BSP boxes,\n"
		"          %ld links of freed entities, %ld of the world entity\n",
		n_scen, st_calls, st_nested, st_nullink, st_leafcap, st_item, st_rotated, st_free, st_world);

	floor_check ("a compared scenario", n_compared, 3500);
	if ((n_scen - n_compared) * 10 > n_scen)
	{
		fprintf (stderr, "COVERAGE: %ld of %ld scenarios undefined in the C, over the 10%% ceiling\n",
			 n_scen - n_compared, n_scen);
		n_fail++;
	}
	floor_check ("a QuakeC touch call", st_calls, 10000);
	floor_check ("a nested touching relink", st_nested, 200);
	floor_check ("a walk meeting a NULL link", st_nullink, 5);
	floor_check ("a link capped at MAX_ENT_LEAFS", st_leafcap, 20);
	floor_check ("an FL_ITEM box", st_item, 1000);
	floor_check ("a rotated BSP box", st_rotated, 500);
	floor_check ("a link of a freed entity", st_free, 500);
	floor_check ("a link of the world entity", st_world, 200);

#ifdef VM_CALLBACKS
	cancellation_case ();
#endif
	printf ("calls %ld\n", st_calls);
	return n_fail != 0;
}
