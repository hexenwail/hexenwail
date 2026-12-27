/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One driver, linked separately to the IEEE C original (generation) or the
 * release Rust archive (REPLAY). Only the generator's optimized pass also
 * measures the engine-flags C build (FAST); its differences are diagnostic.
 *
 * Hulls are generated: random clipnode trees (acyclic, children always
 * deeper, so every walk terminates the way a qbsp tree does), the engine's own
 * box hull (SV_InitBoxHull), axial and slanted planes, slanted planes through
 * grid points (where DotProductDBL's double sum decides the side), points on
 * planes and coincident endpoints.  A separate phase feeds NaN, infinities,
 * -0.0 and denormals into points and plane distances.  Its traces run in
 * timed children, because the C can hang there: a NaN frac never falls below
 * zero, so the backup loop never ends.  There the port must NOT hang: it
 * takes the "backup past 0" exit instead, and everywhere the C returns it
 * must return the same thing.  The driver counts the outcomes it reached --
 * startsolid, inwater, impacts, the "backup past 0" exit -- and fails if any
 * falls below its floor, so a generator change cannot quietly stop reaching
 * a branch.  The coverage build proves the same from the C side: the runner
 * requires every reachable line of the original to run.
 */

#include "quakedef.h"

#include <float.h>
#include <stddef.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef FAST
int f_SV_HullPointContents (hull_t *hull, int num, vec3_t p);
qboolean f_SV_RecursiveHullCheck (hull_t *hull, int num, float p1f, float p2f, vec3_t p1, vec3_t p2, trace_t *trace);
#endif

#ifdef REPLAY
/* The Rust module's layout accessors (world_trace.rs). */
extern size_t WorldMClipNode_sizeof (void), WorldMClipNode_offsetof_planenum (void),
	WorldMClipNode_offsetof_children (void);
extern size_t WorldHull_sizeof (void), WorldHull_alignof (void), WorldHull_offsetof_clipnodes (void),
	WorldHull_offsetof_planes (void), WorldHull_offsetof_firstclipnode (void),
	WorldHull_offsetof_lastclipnode (void), WorldHull_offsetof_clip_mins (void),
	WorldHull_offsetof_clip_maxs (void);
extern size_t WorldTrace_sizeof (void), WorldTrace_alignof (void), WorldTrace_offsetof_allsolid (void),
	WorldTrace_offsetof_startsolid (void), WorldTrace_offsetof_inopen (void),
	WorldTrace_offsetof_inwater (void), WorldTrace_offsetof_fraction (void),
	WorldTrace_offsetof_endpos (void), WorldTrace_offsetof_plane_normal (void),
	WorldTrace_offsetof_plane_dist (void), WorldTrace_offsetof_ent (void);
extern size_t MathlibMPlane_sizeof (void), MathlibMPlane_offsetof_normal (void),
	MathlibMPlane_offsetof_dist (void), MathlibMPlane_offsetof_type (void);
#endif

#ifdef WT_HW
#define WANT_ERROR_FN	"SV_Error"
#else
#define WANT_ERROR_FN	"Sys_Error"
#endif

/* ------------------------------------------------------------------------ */
/* engine stubs                                                             */
/* ------------------------------------------------------------------------ */

static char	con_log[4096];
static size_t	con_len;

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

/* In a forked child, where a fatal call's report goes. */
static int	err_fd = -1;

static void fatal_report (const char *who, const char *fmt, va_list ap)
{
	char	buf[512];
	int	n;

	n = snprintf (buf, sizeof (buf), "%s|", who);
	vsnprintf (buf + n, sizeof (buf) - (size_t) n, fmt, ap);
	if (err_fd < 0)
	{
		fprintf (stderr, "harness bug: %s outside a child: %s\n", who, buf);
		abort ();
	}
	if (write (err_fd, buf, strlen (buf)) < 0)
		_exit (98);
	exit (77);	/* exit, not _exit: the coverage build flushes its counts */
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal_report ("Sys_Error", error, ap);
	va_end (ap);
	exit (99);
}

#ifdef WT_HW
FUNC_NORETURN void SV_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal_report ("SV_Error", error, ap);
	va_end (ap);
	exit (99);
}
#endif

/* ------------------------------------------------------------------------ */
/* deterministic generator                                                  */
/* ------------------------------------------------------------------------ */

static uint64_t	rng = 0x9e3779b97f4a7c15ULL;

static uint32_t rnd (void)
{
	rng ^= rng >> 12;
	rng ^= rng << 25;
	rng ^= rng >> 27;
	return (uint32_t) ((rng * 0x2545f4914f6cdd1dULL) >> 32);
}

static int	allow_odd;	/* NaN, inf, denormals: the odd phase only */
static int	far_faces;	/* the cancellation phase: every plane a far qbsp face */

static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static float frand (float lo, float hi)	{ return lo + (hi - lo) * ((float) rnd () / 4294967296.0f); }

static const int	leaf_contents[] = {
	CONTENTS_EMPTY, CONTENTS_EMPTY, CONTENTS_SOLID, CONTENTS_SOLID, CONTENTS_SOLID,
	CONTENTS_WATER, CONTENTS_SLIME, CONTENTS_LAVA, CONTENTS_SKY,
	CONTENTS_CURRENT_0, CONTENTS_CURRENT_DOWN
};

static float odd_value (void)
{
	switch (rnd () % 8)
	{
	case 0:	return NAN;
	case 1:	return INFINITY;
	case 2:	return -INFINITY;
	case 3:	return -0.0f;
	case 4:	return 1e-40f;		/* denormal */
	case 5:	return FLT_MIN;
	case 6:	return 1e6f;
	default: return -1e6f;
	}
}

/* Where the timed phase reaches past map scale: a normal with one component
 * far below the double rounding window of the others (GCC's -ffast-math
 * regrouping of DotProductDBL moves the sign there), and coordinates near
 * FLT_MAX (t1 = inf, t2 = -inf, frac = inf/inf: a NaN from finite input). */
static long	st_tiny_normal, st_overflow;
static long	st_qbsp;	/* qbsp-style slanted faces, every phase (the
			 * cancellation phase makes nothing else) */

static float rand_dist (void)
{
	switch (rnd () % 4)
	{
	case 0:	return (float) ((int) (rnd () % 257) - 128);
	case 1:	return (float) ((int) (rnd () % 513) - 256) * 0.5f;
	case 2:	return 0.0f;
	default: return frand (-200.0f, 200.0f);
	}
}

#define MAXNODES	48
#define MAXPLANES	24

typedef struct
{
	mclipnode_t	nodes[MAXNODES];
	mplane_t	planes[MAXPLANES];
	hull_t		hull;
	int		nplanes;
	int		root;
} world_t;

static void normalize3 (vec3_t v)
{
	float	l = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l == 0) { v[0] = 1; v[1] = v[2] = 0; return; }
	v[0] /= l; v[1] /= l; v[2] /= l;
}

static void gen_plane (mplane_t *p)
{
	vec3_t	g;
	int	i;
	int	k = far_faces ? 7 : (int) (rnd () % 8);

	if (k == 6 && !allow_odd)
		k = 7;		/* sub-ulp normals: the timed phase only */

	memset (p, 0, sizeof (*p));
	switch (k)
	{
	case 0:		/* axial, the common case */
		p->type = (byte) (rnd () % 3);
		p->normal[p->type] = chance (50) ? 1.0f : -1.0f;
		p->dist = rand_dist ();
		break;
	case 1:		/* slanted, arbitrary */
		p->normal[0] = frand (-1, 1); p->normal[1] = frand (-1, 1); p->normal[2] = frand (-1, 1);
		normalize3 (p->normal);
		p->type = (byte) (3 + rnd () % 3);
		p->dist = rand_dist ();
		break;
	case 5:		/* far from the origin: |t| beyond 2^18, where the f32 and
			 * f64 crosspoints part company */
		p->type = (byte) (rnd () % 6);
		if (p->type < 3)
			p->normal[p->type] = 1.0f;
		else
		{
			p->normal[0] = frand (-1, 1); p->normal[1] = frand (-1, 1); p->normal[2] = frand (-1, 1);
			normalize3 (p->normal);
		}
		p->dist = frand (-3e6f, 3e6f);
		break;
	case 7:		/* a qbsp face: three integer points, the normal from their
			 * cross product in double, normalised, kept slanted unless a
			 * component is exactly 1 -- utils/qbsp/brush.c does no snapping,
			 * so a slope of one unit in thousands ships as ANY* */
		{
			double	a[3], b[3], c[3], u[3], v[3], n[3], l;
			int	ax = (int) (rnd () % 3);
			double	span = (double) (64 + rnd () % 8192);
			/* a map-scale face, or one at the far edge of the float range a
			 * large map reaches -- where near-cancellation in the plane
			 * distance makes the sum's grouping observable */
			double	scale = (far_faces || chance (30)) ? 4e6 : 8192;
			for (i = 0; i < 3; i++)
			{
				a[i] = (double) (int) ((double) ((int) (rnd () % 16385) - 8192) * (scale / 8192));
				b[i] = a[i]; c[i] = a[i];
			}
			b[(ax + 1) % 3] += span;
			c[(ax + 2) % 3] += span;
			b[ax] += (double) ((int) (rnd () % 3) - 1);	/* off axial by a unit */
			c[ax] += (double) ((int) (rnd () % 5) - 2);
			for (i = 0; i < 3; i++) { u[i] = b[i] - a[i]; v[i] = c[i] - a[i]; }
			n[0] = u[1] * v[2] - u[2] * v[1];
			n[1] = u[2] * v[0] - u[0] * v[2];
			n[2] = u[0] * v[1] - u[1] * v[0];
			l = sqrt (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			for (i = 0; i < 3; i++) p->normal[i] = (float) (n[i] / l);
			p->dist = (float) (a[0] * n[0] / l + a[1] * n[1] / l + a[2] * n[2] / l);
			if (p->normal[0] == 1.0f) p->type = 0;
			else if (p->normal[1] == 1.0f) p->type = 1;
			else if (p->normal[2] == 1.0f) p->type = 2;
			else p->type = (byte) (3 + ax);
			st_qbsp++;
		}
		break;
	case 2:		/* 45 degrees through a grid point: the DBL sum decides */
		p->normal[rnd () % 3] = 0.70710677f;
		p->normal[(rnd () % 2) ? 1 : 2] = chance (50) ? 0.70710677f : -0.70710677f;
		normalize3 (p->normal);
		g[0] = (float) ((int) (rnd () % 65) - 32);
		g[1] = (float) ((int) (rnd () % 65) - 32);
		g[2] = (float) ((int) (rnd () % 65) - 32);
		p->dist = p->normal[0] * g[0] + p->normal[1] * g[1] + p->normal[2] * g[2];
		p->type = (byte) (3 + rnd () % 3);
		break;
	case 3:		/* axis-aligned normal on the slanted path */
		p->normal[rnd () % 3] = chance (50) ? 1.0f : -1.0f;
		p->type = (byte) (3 + rnd () % 3);
		p->dist = rand_dist ();
		break;
	case 6:		/* odd phase only: a sub-ulp normal component */
		{
			static const float	tiny[] = { 1e-15f, 1e-12f, 1e-9f, 5e-8f };
			int			ax = (int) (rnd () % 3);
			p->normal[ax] = chance (50) ? 1.0f : -1.0f;
			p->normal[(ax + 1 + (int) (rnd () % 2)) % 3] = tiny[rnd () % 4] * (chance (50) ? 1 : -1);
			p->type = (byte) (3 + rnd () % 3);
			p->dist = chance (50) ? rand_dist () : (float) (int) (rnd () % 4096);
			st_tiny_normal++;
		}
		break;
	case 4:		/* odd values in the plane itself */
		p->type = (byte) (rnd () % 6);
		p->normal[0] = frand (-1, 1); p->normal[1] = frand (-1, 1); p->normal[2] = frand (-1, 1);
		normalize3 (p->normal);
		if (p->type < 3)
		{
			memset (p->normal, 0, sizeof (p->normal));
			p->normal[p->type] = 1.0f;
		}
		p->dist = (allow_odd && chance (30)) ? odd_value () : rand_dist ();
		break;
	}
	p->signbits = (byte) (rnd () & 7);
}

static int gen_child (int i, int last)
{
	if (i < last && chance (60))
		return i + 1 + (int) (rnd () % (unsigned) (last - i));
	return leaf_contents[rnd () % (sizeof (leaf_contents) / sizeof (leaf_contents[0]))];
}

/* A random clipnode tree over [first, last], children strictly deeper. */
static void gen_tree (world_t *w)
{
	int	i, first, count;

	memset (w, 0, sizeof (*w));
	w->nplanes = 1 + (int) (rnd () % MAXPLANES);
	for (i = 0; i < w->nplanes; i++)
		gen_plane (&w->planes[i]);

	first = (int) (rnd () % 3);
	count = 1 + (int) (rnd () % (MAXNODES - 3));
	for (i = 0; i < MAXNODES; i++)
	{
		w->nodes[i].planenum = (int) (rnd () % (unsigned) w->nplanes);
		w->nodes[i].children[0] = gen_child (i, first + count - 1);
		w->nodes[i].children[1] = gen_child (i, first + count - 1);
	}
	w->hull.clipnodes = w->nodes;
	w->hull.planes = w->planes;
	w->hull.firstclipnode = first;
	w->hull.lastclipnode = first + count - 1;
	w->root = first;
}

/* SV_InitBoxHull + SV_HullForBox, as world.c builds them. */
static void gen_box (world_t *w)
{
	int	i, side;
	vec3_t	mins, maxs;

	memset (w, 0, sizeof (*w));
	for (i = 0; i < 3; i++)
	{
		mins[i] = (float) ((int) (rnd () % 129) - 96);
		maxs[i] = mins[i] + (float) (1 + rnd () % 96);
	}
	for (i = 0; i < 6; i++)
	{
		w->nodes[i].planenum = i;
		side = i & 1;
		w->nodes[i].children[side] = CONTENTS_EMPTY;
		w->nodes[i].children[side ^ 1] = (i != 5) ? i + 1 : CONTENTS_SOLID;
		w->planes[i].type = (byte) (i >> 1);
		w->planes[i].normal[i >> 1] = 1;
	}
	w->planes[0].dist = maxs[0];
	w->planes[1].dist = mins[0];
	w->planes[2].dist = maxs[1];
	w->planes[3].dist = mins[1];
	w->planes[4].dist = maxs[2];
	w->planes[5].dist = mins[2];
	w->nplanes = 6;
	w->hull.clipnodes = w->nodes;
	w->hull.planes = w->planes;
	w->hull.firstclipnode = 0;
	w->hull.lastclipnode = 5;
	w->root = 0;
}

static void gen_point (const world_t *w, vec3_t p)
{
	const mplane_t	*pl;
	float		d;
	int		i;

	switch (rnd () % 9)
	{
	case 0:
	case 1:
		for (i = 0; i < 3; i++) p[i] = frand (-160, 160);
		break;
	case 6:		/* large coordinates */
		for (i = 0; i < 3; i++) p[i] = frand (-4e6f, 4e6f);
		break;
	case 8:		/* a move's end just past a slanted plane, at map scale or
			 * millions of units out (the plane may be a far one) */
		pl = &w->planes[rnd () % (unsigned) w->nplanes];
		{
			float	r = chance (30) ? 4e6f : 8192.0f;
			for (i = 0; i < 3; i++) p[i] = frand (-r, r);
		}
		d = pl->normal[0] * p[0] + pl->normal[1] * p[1] + pl->normal[2] * p[2] - pl->dist;
		for (i = 0; i < 3; i++) p[i] -= pl->normal[i] * (d - frand (-1.0f, 1.0f));
		break;
	case 7:		/* a few ulps off a plane, possibly a far one */
		pl = &w->planes[rnd () % (unsigned) w->nplanes];
		for (i = 0; i < 3; i++) p[i] = frand (-64, 64);
		if (pl->type < 3)
		{
			p[pl->type] = pl->dist;
			for (i = (int) (rnd () % 4); i > 0; i--)
				p[pl->type] = nextafterf (p[pl->type], chance (50) ? INFINITY : -INFINITY);
		}
		break;
	case 2:		/* grid points; zero coordinates sometimes -0.0, which is
			 * finite and can come out of the midpoint arithmetic */
		for (i = 0; i < 3; i++)
		{
			p[i] = (float) ((int) (rnd () % 97) - 48);
			if (chance (20)) p[i] = chance (50) ? -0.0f : 0.0f;
		}
		break;
	case 3:		/* on a plane */
		pl = &w->planes[rnd () % (unsigned) w->nplanes];
		for (i = 0; i < 3; i++) p[i] = (float) ((int) (rnd () % 97) - 48);
		if (pl->type < 3)
			p[pl->type] = pl->dist;
		else
		{
			d = pl->normal[0] * p[0] + pl->normal[1] * p[1] + pl->normal[2] * p[2] - pl->dist;
			for (i = 0; i < 3; i++) p[i] -= pl->normal[i] * d;
		}
		break;
	case 4:		/* a hair off a plane */
		pl = &w->planes[rnd () % (unsigned) w->nplanes];
		for (i = 0; i < 3; i++) p[i] = frand (-64, 64);
		if (pl->type < 3)
			p[pl->type] = pl->dist + (chance (50) ? 1 : -1) * (float) DIST_EPSILON * frand (0, 2);
		break;
	default:
		for (i = 0; i < 3; i++) p[i] = frand (-160, 160);
		if (allow_odd && chance (40))
			p[rnd () % 3] = odd_value ();
		if (allow_odd && chance (15))
		{
			p[0] = chance (50) ? 3e38f : -3e38f;
			p[1] = chance (50) ? 3e38f : -3e38f;
			st_overflow++;
		}
		break;
	}
}

/* ------------------------------------------------------------------------ */
/* FNV-1a over each group in call order. Strings include the terminator. */
#define BASIS UINT64_C(14695981039346656037)
static uint64_t digest = BASIS;

static void record (const void *data, size_t len)
{
	const unsigned char *p = data;
	while (len--)
		digest = (digest ^ *p++) * UINT64_C(1099511628211);
}

static void flush_group (const char *kind, long count)
{
	printf ("%s %ld %016llx\n", kind, count, (unsigned long long) digest);
	digest = BASIS;
}

static long	n_traces, n_points, n_fatal, n_fail;
static long	st_clear, st_clip, st_startsolid, st_allsolid, st_inwater, st_inopen;
static long	st_impact, st_backup0, st_odd, st_fatal_hpc, st_fatal_rhc, st_box;
static long n_odd, st_big;
#ifdef FAST
static long st_fast_hung;
enum { PH_MAIN, PH_CANCEL, PH_TIMED, PH_COUNT };
static int	phase = PH_MAIN;
static const char *const phase_name[PH_COUNT] = { "main", "cancellation", "timed" };
static long	fast_ret[PH_COUNT], fast_bits[PH_COUNT], fast_contents[PH_COUNT], st_fatal_fast_differ;
#endif
#ifndef REPLAY
static long st_odd_hung, st_odd_returned;
#endif
/* Traces where, for some plane of the tree at p1 or p2, the float distance
 * rounds differently under the source's grouping of DotProductDBL than under
 * the one GCC's -ffast-math build uses ((n0p0 + n1p1) + (n2p2 - dist), read
 * off the f_ object's disassembly).  Computed here, independent of any
 * compiler.  It shows the inputs reach the regime where the grouping is a
 * different number, not that a trace's output changes: most such planes are
 * never visited, or the difference does not survive to the result.  What
 * output-level detection there is, is the mutant record in the commit that
 * added this: a port summing GCC's way fails directed_regrouping_case and
 * 1-6 generated traces, depending on the seed. */
static long	st_grouping_main, st_grouping_cancel;

static void report (const char *what, long id, const char *detail)
{
	n_fail++;
	if (n_fail <= 12)
		fprintf (stderr, "MISMATCH %s #%ld: %s\n", what, id, detail);
}

static void hexdump (char *out, size_t sz, const void *p, size_t n)
{
	const unsigned char	*b = (const unsigned char *) p;
	size_t			i, o = 0;
	for (i = 0; i < n && o + 3 < sz; i++)
		o += (size_t) snprintf (out + o, sz - o, "%02x", b[i]);
}

/* Every NaN as one bit pattern.  Which NaN an operation returns when an
 * operand is already NaN is unspecified by IEEE 754, and x86 returns the
 * first operand's -- so `p1 + frac*d` gives +qNaN or -qNaN depending on
 * which way round the compiler emits a commutative add.  GCC and rustc pick
 * differently, and nothing in the engine reads a NaN's bits; a NaN where the
 * other side has a number is still a mismatch. */
static void canon_nan (float *f)
{
	if (isnan (*f))
	{
		uint32_t	q = 0x7fc00000u;
		memcpy (f, &q, sizeof (q));
	}
}

static void canon_trace (trace_t *t)
{
	int	i;
	canon_nan (&t->fraction);
	canon_nan (&t->plane.dist);
	for (i = 0; i < 3; i++)
	{
		canon_nan (&t->endpos[i]);
		canon_nan (&t->plane.normal[i]);
	}
}

static void init_trace (trace_t *t, const vec3_t p2)
{
	if (chance (75))
	{
		memset (t, 0, sizeof (*t));
		t->fraction = 1;
		t->allsolid = true;
		VectorCopy (p2, t->endpos);
	}
	else
	{
		unsigned char	*b = (unsigned char *) t;
		size_t		i;
		for (i = 0; i < sizeof (*t); i++)
			b[i] = (unsigned char) rnd ();
		/* qboolean fields as the engine leaves them: 0 or 1 */
		t->allsolid = (qboolean) (rnd () & 1);
		t->startsolid = (qboolean) (rnd () & 1);
		t->inopen = (qboolean) (rnd () & 1);
		t->inwater = (qboolean) (rnd () & 1);
	}
}

static int grouping_matters (const mplane_t *pl, const vec3_t p)
{
	double	a = (double) pl->normal[0] * (double) p[0];
	double	b = (double) pl->normal[1] * (double) p[1];
	double	c = (double) pl->normal[2] * (double) p[2];
	volatile float	src = (float) (((a + b) + c) - (double) pl->dist);
	volatile float	alt = (float) ((a + b) + (c - (double) pl->dist));
	return pl->type >= 3 && memcmp ((const void *) &src, (const void *) &alt, sizeof (float)) != 0;
}

static void record_trace (world_t *w, int num, float p1f, float p2f, const vec3_t p1, const vec3_t p2)
{
	trace_t init, tc;
	vec3_t c1, c2;
	world_t before = *w;
	int rc;

	n_traces++;
	init_trace (&init, p2);
	tc = init;
	VectorCopy (p1, c1); VectorCopy (p2, c2);
	con_len = 0; con_log[0] = 0;
	rc = SV_RecursiveHullCheck (&w->hull, num, p1f, p2f, c1, c2, &tc);
	canon_trace (&tc);
	record (&rc, sizeof (rc));
	record (&tc, sizeof (tc));
	record (con_log, con_len + 1);
	if (strstr (con_log, "backup past 0")) st_backup0++;
	if (memcmp (c1, p1, sizeof (c1)) || memcmp (c2, p2, sizeof (c2)) || memcmp (&before, w, sizeof (*w)))
		report ("trace", n_traces, "modified input");
#ifdef FAST
	{
		trace_t tf = init;
		char log_c[sizeof (con_log)];
		int rf;
		memcpy (log_c, con_log, con_len + 1);
		con_len = 0; con_log[0] = 0;
		rf = f_SV_RecursiveHullCheck (&w->hull, num, p1f, p2f, c1, c2, &tf);
		canon_trace (&tf);
		if (rf != rc) fast_ret[phase]++;
		else if (memcmp (&tf, &tc, sizeof (tf)) || strcmp (con_log, log_c)) fast_bits[phase]++;
		if (memcmp (c1, p1, sizeof (c1)) || memcmp (c2, p2, sizeof (c2)) || memcmp (&before, w, sizeof (*w)))
			report ("fast trace", n_traces, "modified input");
	}
#endif
	{
		int	i;
		for (i = 0; i < w->nplanes; i++)
			if (grouping_matters (&w->planes[i], p1) || grouping_matters (&w->planes[i], p2))
			{
				if (far_faces) st_grouping_cancel++; else st_grouping_main++;
				break;
			}
	}

	if (rc) st_clear++; else st_clip++;
	if (tc.startsolid && !init.startsolid) st_startsolid++;
	if (init.allsolid && tc.allsolid) st_allsolid++;
	if (tc.inwater && !init.inwater) st_inwater++;
	if (tc.inopen && !init.inopen) st_inopen++;
	if (!rc && !tc.allsolid && tc.fraction < init.fraction) st_impact++;
}

static int finite3 (const vec3_t v)
{
	return isfinite (v[0]) && isfinite (v[1]) && isfinite (v[2]);
}

static void record_point (world_t *w, int num, const vec3_t p)
{
	vec3_t q;
	world_t before = *w;
	int result;

	n_points++;
	VectorCopy (p, q);
	con_len = 0; con_log[0] = 0;
	result = SV_HullPointContents (&w->hull, num, q);
	record (&result, sizeof (result));
	record (con_log, con_len + 1);
	if (memcmp (p, q, sizeof (q)) || memcmp (&before, w, sizeof (*w)))
		report ("point", n_points, "modified input");
#ifdef FAST
	if (f_SV_HullPointContents (&w->hull, num, q) != result) fast_contents[phase]++;
#endif
}

typedef enum { CALL_HPC, CALL_RHC } call_t;

/* Run one call in a child; return what it reported: "<error fn>|<message>"
 * for a fatal call, "RETURNED|<rc>|<trace bytes>" for a normal return. */

static void run_child (int fast, call_t call, world_t *w, int num, float p1f, float p2f,
		       const vec3_t p1, const vec3_t p2, const trace_t *init, char *out, size_t outsz)
{
	int	fds[2], status;
	pid_t	pid;
	ssize_t	n;
	size_t	got = 0;

	if (pipe (fds) != 0) { perror ("pipe"); exit (2); }
	fflush (NULL);
	pid = fork ();
	if (pid < 0) { perror ("fork"); exit (2); }
	if (pid == 0)
	{
		trace_t	t = *init;
		vec3_t	a, b;
		char	buf[sizeof (con_log) + 256];
		int	rc;

		struct itimerval	it;

		close (fds[0]);
		err_fd = fds[1];
		/* A NaN frac never drops below 0, so the C's backup loop can spin
		 * forever; 100 ms is ample for any finite trace here.  SIGPROF's
		 * default action ends the child, and the parent calls that HUNG.
		 * CPU time, not wall-clock (world_move's harness does the same): a
		 * loaded CI runner must not turn a slow return into a hang -- the
		 * same ITIMER_REAL pattern flaked sv_main_inv's harness. */
		memset (&it, 0, sizeof (it));
		it.it_value.tv_usec = 100000;
		setitimer (ITIMER_PROF, &it, NULL);
		con_len = 0; con_log[0] = 0;
		VectorCopy (p1, a); VectorCopy (p2, b);
#ifdef FAST
		if (fast)
		{
			if (call == CALL_HPC) rc = f_SV_HullPointContents (&w->hull, num, a);
			else rc = f_SV_RecursiveHullCheck (&w->hull, num, p1f, p2f, a, b, &t);
		}
		else
#endif
		if (call == CALL_HPC) rc = SV_HullPointContents (&w->hull, num, a);
		else rc = SV_RecursiveHullCheck (&w->hull, num, p1f, p2f, a, b, &t);
		if (call == CALL_HPC)
			snprintf (buf, sizeof (buf), "RETURNED|%d|%s", rc, con_log);
		else
		{
			char hx[200];
			canon_trace (&t);
			hexdump (hx, sizeof (hx), &t, sizeof (t));
			snprintf (buf, sizeof (buf), "RETURNED|%d|%s|%s", rc, hx, con_log);
		}
		memset (&it, 0, sizeof (it));
		setitimer (ITIMER_PROF, &it, NULL);	/* returned: off before writing and exiting */
		if (write (err_fd, buf, strlen (buf)) < 0)
			_exit (98);
		exit (0);
	}
	close (fds[1]);
	while (got + 1 < outsz && (n = read (fds[0], out + got, outsz - 1 - got)) > 0)
		got += (size_t) n;
	out[got] = 0;
	close (fds[0]);
	if (waitpid (pid, &status, 0) < 0) { perror ("waitpid"); exit (2); }
	if (WIFSIGNALED (status) && WTERMSIG (status) == SIGPROF)
		snprintf (out, outsz, "HUNG");
	else if (!WIFEXITED (status) || (WEXITSTATUS (status) != 0 && WEXITSTATUS (status) != 77))
		snprintf (out, outsz, "CRASHED|status %d", status);
}

#ifdef FAST
/* The C's __thisfunc__ names the renamed f_ function; strip that prefix,
 * which is the harness's renaming, not the original's text. */
static void unrename (char *s)
{
	char	*p;
	while ((p = strstr (s, "f_SV_")) != NULL)
		memmove (p, p + 2, strlen (p + 2) + 1);
}
#endif

static void record_fatal (call_t call, world_t *w, int num)
{
	char oc[sizeof (con_log) + 256];
	vec3_t	p1, p2;
	trace_t	init;

	n_fatal++;
	gen_point (w, p1);
	gen_point (w, p2);
	init_trace (&init, p2);
	run_child (0, call, w, num, 0, 1, p1, p2, &init, oc, sizeof (oc));
	record (oc, strlen (oc) + 1);
#ifdef FAST
	{
		char of[sizeof (oc)];
		run_child (1, call, w, num, 0, 1, p1, p2, &init, of, sizeof (of));
		unrename (of);
		if (strcmp (of, oc)) st_fatal_fast_differ++;
	}
#endif
	if (strncmp (oc, "RETURNED|", 9) == 0)
		return;
	if (strncmp (oc, WANT_ERROR_FN "|", strlen (WANT_ERROR_FN) + 1) != 0 ||
	    !strstr (oc, ": bad node number"))
	{
		report ("fatal", n_fatal, oc);
		return;
	}
	if (strstr (oc, "|SV_HullPointContents:")) st_fatal_hpc++;
	if (strstr (oc, "|SV_RecursiveHullCheck:")) st_fatal_rhc++;
}

/* Keep individual IDs so the replay can enforce the backup exit precisely
 * where the IEEE build loops, without imposing that exception elsewhere. */
static void record_timed (world_t *w, int num, const vec3_t p1, const vec3_t p2)
{
	char oc[sizeof (con_log) + 256];
	trace_t init;
	int backup;

	n_odd++;
	init_trace (&init, p2);
	run_child (0, CALL_RHC, w, num, 0, 1, p1, p2, &init, oc, sizeof (oc));
#ifdef FAST
	char of[sizeof (oc)];
	run_child (1, CALL_RHC, w, num, 0, 1, p1, p2, &init, of, sizeof (of));
	unrename (of);
#endif
#ifndef REPLAY
	if (!strcmp (oc, "HUNG"))
	{
		printf ("timed %ld hung\n", n_odd);
		st_odd_hung++;
		return;
	}
	st_odd_returned++;
#endif
	if (strncmp (oc, "RETURNED|", 9) && strncmp (oc, WANT_ERROR_FN "|", strlen (WANT_ERROR_FN) + 1))
		report ("timed", n_odd, oc);
	backup = !strncmp (oc, "RETURNED|0|", 11) && strstr (oc, "|[2]backup past 0\n");
	record (oc, strlen (oc) + 1);
	flush_group (backup ? "backup" : "timed", n_odd);
#ifdef FAST
	if (!strcmp (of, "HUNG")) st_fast_hung++;
	else if (strcmp (of, oc))
	{
		if (!strncmp (of, "RETURNED|", 9) && !strncmp (oc, "RETURNED|", 9) && atoi (of + 9) != atoi (oc + 9))
			fast_ret[PH_TIMED]++;
		else fast_bits[PH_TIMED]++;
	}
#endif
}

/* A tree with one node pointing outside the valid range. */
static void break_tree (world_t *w)
{
	int	i = w->hull.firstclipnode + (int) (rnd () % (unsigned) (w->hull.lastclipnode - w->hull.firstclipnode + 1));
	int	bad;

	if (w->hull.firstclipnode > 0 && chance (40))
		bad = w->hull.firstclipnode - 1;
	else
		bad = w->hull.lastclipnode + 1 + (int) (rnd () % 3);
	w->nodes[i].children[rnd () & 1] = bad;
}

/* ------------------------------------------------------------------------ */

/* The case the second review found, kept as a fixed regression: normal
 * (1e-15, 0, 1), dist 1000, the point (-1, 0, 1000) on the plane.  The C
 * source says d = 0, so child 0 (EMPTY); GCC's -ffast-math build regroups
 * the sum and lands on child 1 (SOLID).  The port must say what the source
 * says.  The engine-flags answer is printed, so a compiler that stops
 * regrouping shows up here rather than silently. */
static void directed_regrouping_case (void)
{
	world_t	w;
	vec3_t	pt = { -1, 0, 1000 }, a = { -1, 0, 1001 }, b = { -1, 0, 1000 };

	memset (&w, 0, sizeof (w));
	w.planes[0].normal[0] = 1e-15f;
	w.planes[0].normal[2] = 1.0f;
	w.planes[0].type = 5;
	w.planes[0].dist = 1000;
	w.nodes[0].planenum = 0;
	w.nodes[0].children[0] = CONTENTS_EMPTY;
	w.nodes[0].children[1] = CONTENTS_SOLID;
	w.nplanes = 1;
	w.hull.clipnodes = w.nodes;
	w.hull.planes = w.planes;
	w.hull.firstclipnode = 0;
	w.hull.lastclipnode = 0;
	{
		trace_t trace;
		int contents, rc;
		con_len = 0; con_log[0] = 0;
		contents = SV_HullPointContents (&w.hull, 0, pt);
		if (contents != CONTENTS_EMPTY)
			report ("directed", 1, "sub-ulp normal changed the point contents");
#ifdef FAST
		fprintf (stderr, "directed: sub-ulp normal: IEEE %d, -ffast-math %d\n", contents,
			 f_SV_HullPointContents (&w.hull, 0, pt));
#endif
		memset (&trace, 0, sizeof (trace));
		trace.fraction = 1; trace.allsolid = true; VectorCopy (b, trace.endpos);
		rc = SV_RecursiveHullCheck (&w.hull, 0, 0, 1, a, b, &trace);
		canon_trace (&trace);
		record (&contents, sizeof (contents));
		record (&rc, sizeof (rc));
		record (&trace, sizeof (trace));
		record (con_log, con_len + 1);
	}

	/* The same point in the pmovetst harness is empty. A single-precision
	 * dot would put it directly on the plane instead of inside solid. */
	VectorSet (w.planes[0].normal, 0.6f, 0.8f, 0);
	w.planes[0].type = 3;
	w.planes[0].dist = -5;
	VectorSet (pt, -3, -4, 0);
	record_point (&w, 0, pt);
	record_trace (&w, 0, 0, 1, pt, pt);
	if (SV_HullPointContents (&w.hull, 0, pt) != CONTENTS_SOLID)
		report ("directed", 3, "world query rounded the dot to single precision");
}

static void floor_check (const char *name, long have, long want)
{
	if (have < want)
	{
		fprintf (stderr, "COVERAGE: %s reached %ld time(s), floor %ld -- the generator stopped reaching it\n",
			 name, have, want);
		n_fail++;
	}
}

#ifdef REPLAY
/* Query a known box on a lattice including every edge and corner. */
static void box_grid (void)
{
	world_t w;
	int x, y, z, i;
	gen_box (&w);
	for (i = 0; i < 3; i++)
	{
		w.planes[2*i].dist = 2 + i;
		w.planes[2*i+1].dist = -1 - i;
	}
	for (x = -5; x <= 5; x++)
	for (y = -5; y <= 5; y++)
	for (z = -5; z <= 5; z++)
	{
		vec3_t p = { x, y, z };
		printf ("%d\n", SV_HullPointContents (&w.hull, 0, p));
	}
}
#endif

int main (int argc, char **argv)
{
	world_t	w;
	vec3_t	p1, p2;
	int	iw, k, num;
	float	p1f, p2f, t;

#ifdef REPLAY
	/* The shared structs, from this target's own headers, against the Rust
	 * module's layout.  abi_layout.c checks its copies of them on every
	 * target, wasm32 included; this is what ties those copies to the real
	 * headers. */
#define LAYOUT(what, c, r) do { if ((size_t) (c) != (r)) { \
		fprintf (stderr, "LAYOUT: %s is %zu in C, %zu in Rust\n", what, (size_t) (c), (size_t) (r)); \
		return 2; } } while (0)
	LAYOUT ("sizeof(mclipnode_t)", sizeof (mclipnode_t), WorldMClipNode_sizeof ());
	LAYOUT ("mclipnode_t.planenum", offsetof (mclipnode_t, planenum), WorldMClipNode_offsetof_planenum ());
	LAYOUT ("mclipnode_t.children", offsetof (mclipnode_t, children), WorldMClipNode_offsetof_children ());
	LAYOUT ("sizeof(mclipnode_t.children[0])", sizeof (((mclipnode_t *) 0)->children[0]), sizeof (int));
	LAYOUT ("sizeof(hull_t)", sizeof (hull_t), WorldHull_sizeof ());
	LAYOUT ("alignof(hull_t)", _Alignof (hull_t), WorldHull_alignof ());
	LAYOUT ("hull_t.clipnodes", offsetof (hull_t, clipnodes), WorldHull_offsetof_clipnodes ());
	LAYOUT ("hull_t.planes", offsetof (hull_t, planes), WorldHull_offsetof_planes ());
	LAYOUT ("hull_t.firstclipnode", offsetof (hull_t, firstclipnode), WorldHull_offsetof_firstclipnode ());
	LAYOUT ("hull_t.lastclipnode", offsetof (hull_t, lastclipnode), WorldHull_offsetof_lastclipnode ());
	LAYOUT ("hull_t.clip_mins", offsetof (hull_t, clip_mins), WorldHull_offsetof_clip_mins ());
	LAYOUT ("hull_t.clip_maxs", offsetof (hull_t, clip_maxs), WorldHull_offsetof_clip_maxs ());
	LAYOUT ("sizeof(trace_t)", sizeof (trace_t), WorldTrace_sizeof ());
	LAYOUT ("alignof(trace_t)", _Alignof (trace_t), WorldTrace_alignof ());
	LAYOUT ("trace_t.allsolid", offsetof (trace_t, allsolid), WorldTrace_offsetof_allsolid ());
	LAYOUT ("trace_t.startsolid", offsetof (trace_t, startsolid), WorldTrace_offsetof_startsolid ());
	LAYOUT ("trace_t.inopen", offsetof (trace_t, inopen), WorldTrace_offsetof_inopen ());
	LAYOUT ("trace_t.inwater", offsetof (trace_t, inwater), WorldTrace_offsetof_inwater ());
	LAYOUT ("trace_t.fraction", offsetof (trace_t, fraction), WorldTrace_offsetof_fraction ());
	LAYOUT ("trace_t.endpos", offsetof (trace_t, endpos), WorldTrace_offsetof_endpos ());
	LAYOUT ("trace_t.plane.normal", offsetof (trace_t, plane.normal), WorldTrace_offsetof_plane_normal ());
	LAYOUT ("trace_t.plane.dist", offsetof (trace_t, plane.dist), WorldTrace_offsetof_plane_dist ());
	LAYOUT ("trace_t.ent", offsetof (trace_t, ent), WorldTrace_offsetof_ent ());
	LAYOUT ("sizeof(qboolean)", sizeof (qboolean), sizeof (int));
	LAYOUT ("sizeof(mplane_t)", sizeof (mplane_t), MathlibMPlane_sizeof ());
	LAYOUT ("mplane_t.normal", offsetof (mplane_t, normal), MathlibMPlane_offsetof_normal ());
	LAYOUT ("mplane_t.dist", offsetof (mplane_t, dist), MathlibMPlane_offsetof_dist ());
	LAYOUT ("mplane_t.type", offsetof (mplane_t, type), MathlibMPlane_offsetof_type ());
#undef LAYOUT
	if (argc == 2 && !strcmp (argv[1], "--grid"))
	{
		box_grid ();
		return 0;
	}
#endif

	for (iw = 0; iw < 6000; iw++)
	{
		if (iw % 5 == 0) { gen_box (&w); st_box++; }
		else gen_tree (&w);

		for (k = 0; k < 24; k++)
		{
			gen_point (&w, p1);
			switch (rnd () % 5)
			{
			case 0:	VectorCopy (p1, p2); break;
			case 1:	gen_point (&w, p2); p2[rnd () % 3] = p1[rnd () % 3]; break;
			default: gen_point (&w, p2); break;
			}
			if (chance (75)) { p1f = 0; p2f = 1; }
			else
			{
				p1f = frand (0, 1); p2f = frand (0, 1);
				if (chance (70) && p1f > p2f) { t = p1f; p1f = p2f; p2f = t; }
			}
			if (fabsf (p1[0]) > 1e6f || fabsf (p1[1]) > 1e6f || fabsf (p1[2]) > 1e6f)
				st_big++;
			num = chance (85) ? w.root
				: (chance (50) ? leaf_contents[rnd () % (sizeof (leaf_contents) / sizeof (leaf_contents[0]))]
					       : w.hull.firstclipnode + (int) (rnd () % (unsigned) (w.hull.lastclipnode - w.hull.firstclipnode + 1)));
			record_trace (&w, num, p1f, p2f, p1, p2);

			gen_point (&w, p1);
			record_point (&w, num, p1);
		}
		if ((iw + 1) % 50 == 0) flush_group ("main", 50 * 24 * 2);
	}

	directed_regrouping_case ();
	flush_group ("directed", 2);

	/* The cancellation phase.  Every plane is a qbsp face millions of units
	 * out, and every move crosses one a few units either side of it: there
	 * the plane distance is a near-cancelling sum, and its grouping decides
	 * the low bits of t1/t2.  This is where a port that summed DotProductDBL
	 * any other way than the source would be caught. */
	far_faces = 1;
#ifdef FAST
	phase = PH_CANCEL;
#endif
	/* At any scale the float t carries the sum's rounding error past a
	 * rounding boundary in only a percent or two of crossings (the point
	 * itself is quantised to a fraction of a unit out there), so this phase
	 * needs volume: 60,000 traces, for a census floor of 400 (observed:
	 * 547 in this phase; the main phase adds about 75 of its own). */
	for (iw = 0; iw < 5000; iw++)
	{
		gen_tree (&w);
		for (k = 0; k < 12; k++)
		{
			const mplane_t	*pl = &w.planes[rnd () % (unsigned) w.nplanes];
			vec3_t		base;
			float		d, u1, u2;
			int		i;

			for (i = 0; i < 3; i++) base[i] = frand (-4e6f, 4e6f);
			d = pl->normal[0] * base[0] + pl->normal[1] * base[1] + pl->normal[2] * base[2] - pl->dist;
			for (i = 0; i < 3; i++) base[i] -= pl->normal[i] * d;
			/* log-uniform from 1e-5 to 8 units: the closer to the plane,
			 * the smaller t's float ulp, and the likelier the sum's own
			 * rounding error shows in it */
			u1 = powf (10.0f, frand (-5.0f, 0.9f));
			u2 = powf (10.0f, frand (-5.0f, 0.9f));
			for (i = 0; i < 3; i++)
			{
				p1[i] = base[i] + pl->normal[i] * u1;
				p2[i] = base[i] - pl->normal[i] * u2;
			}
			if (chance (50)) { vec3_t t; VectorCopy (p1, t); VectorCopy (p2, p1); VectorCopy (t, p2); }
			record_trace (&w, w.root, 0, 1, p1, p2);
			record_point (&w, w.root, p1);
		}
		if ((iw + 1) % 100 == 0) flush_group ("cancellation", 100 * 12 * 2);
	}
	far_faces = 0;
#ifdef FAST
	phase = PH_TIMED;
#endif

	/* the odd phase: NaN, infinities and denormals in points and plane
	 * distances.  Point walks always terminate, so they stay in-process;
	 * traces go to timed children: where the IEEE C hangs, the port must
	 * take its "backup past 0" exit instead, and it must never hang. */
	allow_odd = 1;
	for (iw = 0; iw < 400; iw++)
	{
		gen_tree (&w);
		for (k = 0; k < 2; k++)
		{
			gen_point (&w, p1);
			gen_point (&w, p2);
			if (chance (60))
				p1[rnd () % 3] = odd_value ();
			if (!finite3 (p1) || !finite3 (p2))
				st_odd++;
			record_timed (&w, w.root, p1, p2);
		}
		for (k = 0; k < 16; k++)
		{
			gen_point (&w, p1);
			record_point (&w, w.root, p1);
		}
		flush_group ("odd-points", 16);
	}
	allow_odd = 0;

	/* fatal paths: bad children reached from either function, and bad
	 * starting numbers handed straight to each */
	for (iw = 0; iw < 400; iw++)
	{
		gen_tree (&w);
		break_tree (&w);
		record_fatal (CALL_RHC, &w, w.root);
		record_fatal (CALL_HPC, &w, w.root);
		num = chance (50) ? w.hull.lastclipnode + 1 + (int) (rnd () % 4)
			: (w.hull.firstclipnode > 0 ? w.hull.firstclipnode - 1 : w.hull.lastclipnode + 1);
		record_fatal (chance (50) ? CALL_HPC : CALL_RHC, &w, num);
		if ((iw + 1) % 25 == 0) flush_group ("fatal", 75);
	}

	fprintf (stderr, "timed phase: %ld sub-ulp-normal planes, %ld near-overflow points\n", st_tiny_normal, st_overflow);
	fprintf (stderr, "generated: %ld qbsp-style faces; traces where the two DotProductDBL groupings round apart:\n"
		"            %ld in the main phase, %ld in the cancellation phase\n",
		st_qbsp, st_grouping_main, st_grouping_cancel);
#ifdef FAST
	{
		int	ph;
		for (ph = 0; ph < PH_COUNT; ph++)
			fprintf (stderr, "            -ffast-math C vs IEEE, %s phase (counted, not held): %ld returns, %ld trace results, %ld point contents\n",
				phase_name[ph], fast_ret[ph], fast_bits[ph], fast_contents[ph]);
		fprintf (stderr, "            -ffast-math C, timed phase: %ld hang(s) where IEEE C returns\n", st_fast_hung);
		fprintf (stderr, "            -ffast-math C vs IEEE, fatal phase (counted, not held): %ld outcomes\n", st_fatal_fast_differ);
	}
#endif
	fprintf (stderr, "outcomes: clear %ld, clipped %ld, startsolid %ld, allsolid %ld, inwater %ld, inopen %ld,\n"
		"          impacts %ld, backup-past-0 %ld, box hulls %ld,\n"
		"          timed-phase traces %ld, fatal in SV_HullPointContents %ld, in SV_RecursiveHullCheck %ld\n",
		st_clear, st_clip, st_startsolid, st_allsolid, st_inwater, st_inopen,
		st_impact, st_backup0, st_box, n_odd, st_fatal_hpc, st_fatal_rhc);

	floor_check ("a clear trace", st_clear, 1000);
	floor_check ("a clipped trace", st_clip, 1000);
	floor_check ("startsolid", st_startsolid, 500);
	floor_check ("allsolid kept", st_allsolid, 500);
	floor_check ("inwater", st_inwater, 500);
	floor_check ("inopen", st_inopen, 500);
	floor_check ("an impact", st_impact, 1000);
	floor_check ("the \"backup past 0\" exit", st_backup0, 20);
	floor_check ("a non-finite segment", st_odd, 100);
#ifndef REPLAY
	floor_check ("a non-finite trace the IEEE C hangs on (the port's exit)", st_odd_hung, 5);
	floor_check ("a non-finite trace the IEEE C returns from", st_odd_returned, 50);
#endif
	floor_check ("a coordinate beyond 1e6", st_big, 2000);
	floor_check ("a qbsp-style slanted face", st_qbsp, 10000);
	floor_check ("a cancellation-phase trace where the two groupings round apart", st_grouping_cancel, 400);
	floor_check ("a sub-ulp normal component (timed phase)", st_tiny_normal, 100);
	floor_check ("a coordinate near FLT_MAX (timed phase)", st_overflow, 50);
	floor_check ("a fatal call in SV_HullPointContents", st_fatal_hpc, 50);
	floor_check ("a fatal call in SV_RecursiveHullCheck", st_fatal_rhc, 50);

	if (n_fail) return 1;
	printf ("counts %ld %ld %ld %ld\n", n_traces, n_points, n_fatal, n_odd);
	return 0;
}
