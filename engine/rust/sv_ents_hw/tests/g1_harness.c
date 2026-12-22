/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * g1_harness.c -- engine/rust/src/sv_ents_hw.rs against the C original of
 * HexenWorld's fat PVS and packed missile and raven updates (sv_ents.c, #469
 * slice G1), in one binary.
 *
 * run_g1_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/world_target.c and
 * engine/rust/sv_ents_hw_target.c compiled in, and links the C original
 * twice: c_*, built as plain IEEE C, which the Rust must match byte for byte,
 * and f_*, built with the engine's -O2 -ffast-math, whose differences from
 * c_* are counted and printed but not enforced (see sv_ents_hw.rs).
 *
 * Each case does both halves of the slice from one seed:
 *
 * The fat PVS.  A random BSP tree of up to 31 nodes over up to 48 leafs,
 * planes axial or oblique, often exactly 8 units from the viewer or a hair
 * either side (`d > 8' and `d < -8' are the edges), sometimes NaN; leaf
 * contents empty, solid and the liquids; a random PVS row per leaf; the
 * world's numleafs from 0 to 400, unrelated to the tree as it can be in a
 * real map (numleafs sizes the clear, the tree decides the walk).  The three
 * fat PVS buffers start as the same random bytes, so a clear of the wrong
 * length shows in the bytes past it.  Compared: the returned pointer (each
 * side's own buffer), the whole buffer, and the log of Mod_LeafPVS calls in
 * order, each with its leaf and model.
 *
 * The packed updates.  The three model indices drawn from a small pool, so
 * they are often equal to each other (the magic missile test comes first)
 * and often -1 (no such model on the map); up to 110 edicts with modelindex
 * one of the three, another index, a fraction or NaN, so a list overflows
 * its 32 often; origins across and past the 13-bit range, angles at and
 * either side of every packed step and past the int range, scales at the
 * ice mace window's double edges, odd frames.  The lists are emptied with
 * SV_ClearPackedEntities (the C side's three counters zeroed as
 * SV_WriteEntitiesToClient did), each edict is offered to both, and the
 * return values compared; then SV_EmitPackedEntities writes into a sizebuf of
 * random size, fill and allowoverflow, once or twice.  Compared: whether a
 * fatal call (SZ_GetSpace's Sys_Error) ended it and its text, cursize, the
 * overflowed flag, every byte of the buffer up to maxsize, and every console
 * line (the overflow notice).
 *
 * After the random cases come the directed ones: the largest world the fat
 * PVS buffer holds (65504 leafs, all 8191 bytes), and the two worlds past
 * it, where the C wrote past its array and the Rust stops with SV_Error (the
 * one departure, sv_ents_hw.rs's header); those two run on the Rust alone.
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice */
#define DECLARE_SIDE(P) \
	byte	*P##SV_FatPVS (vec3_t org); \
	qboolean	P##SV_AddMissileUpdate (edict_t *ent); \
	void	P##SV_EmitPackedEntities (sizebuf_t *msg); \
	extern byte	P##fatpvs[MAX_MAP_LEAFS/8]; \
	extern int	P##nummissiles, P##numravens, P##numraven2s;
DECLARE_SIDE(c_)
DECLARE_SIDE(f_)

/* the engine's storage */
server_t	sv;
sv_globals_t	sv_globals;
sizebuf_t	net_message;
int		sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;
/* what sv_ents_hw_target.c's slice G4 accessors read; unused here */
server_static_t	svs;
cvar_t		dmMode;
int		pr_edict_size;

#define NE_MAX		110
#define NNODE_MAX	31
#define NLEAF_MAX	48
#define PVSROW		64	/* > (400 + 31) >> 3, the most a random world clears */
#define BIGPVS		(MAX_MAP_LEAFS/8 + 64)
#define MSGMAX		1024
#define LOGMAX		16384

enum { SIDE_C, SIDE_F, SIDE_RUST };

/* --- random --------------------------------------------------------------- */

static uint64_t	rng;
static uint32_t rnd (void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t) (rng >> 16);
}
static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static int irand (int n)	{ return n > 0 ? (int) (rnd () % (uint32_t) n) : 0; }
static float frand (float lo, float hi)	{ return lo + (hi - lo) * ((float) rnd () / 4294967296.0f); }

/* a float one or two ulps either side of v, or v */
static float jitter (float v)
{
	switch (irand (5))
	{
	case 0: return nextafterf (v, -INFINITY);
	case 1: return nextafterf (v, INFINITY);
	case 2: return nextafterf (nextafterf (v, INFINITY), INFINITY);
	case 3: return nextafterf (nextafterf (v, -INFINITY), -INFINITY);
	default: return v;
	}
}

/* set when a generator hands out a NaN or an infinity: -ffast-math assumes
 * neither, so the engine-flags count is split on it */
static int	nonfinite;

static float odd_float (void)
{
	static const float odd[] = { 0.0f, -0.0f, 1e10f, -1e10f, 3e9f, -3e9f,
		2147483520.0f, -2147483648.0f, 2147483648.0f };
	switch (irand (4))
	{
	case 0: nonfinite = 1; return NAN;
	case 1: nonfinite = 1; return irand (2) ? INFINITY : -INFINITY;
	default: return odd[irand ((int) (sizeof (odd) / sizeof (odd[0])))];
	}
}

/* --- the log, per side ------------------------------------------------------ */

static char	logs[3][LOGMAX];
static size_t	loglen[3];
static int	side;

static void logv (const char *fmt, va_list ap)
{
	size_t	room = LOGMAX - loglen[side];
	int	n;

	if (room <= 1)
		return;
	n = vsnprintf (logs[side] + loglen[side], room, fmt, ap);
	if (n > 0)
		loglen[side] += (size_t) n < room ? (size_t) n : room - 1;
}

static void logf_ (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
}

/* --- the engine functions the port and the C call ----------------------------- */

static jmp_buf	fatal_jmp;
static int	fatal_armed;
static int	fatal_hit[3];

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("\n");
}

static FUNC_NORETURN void fatal (const char *tag, const char *fmt, va_list ap)
{
	logf_ ("%s: ", tag);
	logv (fmt, ap);
	logf_ ("\n");
	fatal_hit[side] = 1;
	if (!fatal_armed)
	{
		fprintf (stderr, "harness bug: an unarmed %s: %s\n", tag, logs[side]);
		abort ();
	}
	longjmp (fatal_jmp, 1);
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal ("Sys_Error", error, ap);
}

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal ("SV_Error", error, ap);
}

void *Hunk_AllocName (int size, const char *name)	{ (void) size; (void) name; abort (); }

/* --- the world ---------------------------------------------------------------- */

static qmodel_t	world;
static mnode_t	nodes[NNODE_MAX];
static mleaf_t	leafs[NLEAF_MAX];
static mplane_t	planes[NNODE_MAX];
static byte	leafpvs[NLEAF_MAX][PVSROW];
static byte	bigpvs[BIGPVS];
static int	use_bigpvs;
static int	nnodes, nleafs;
static vec3_t	view;

byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	static byte	nodepvs[BIGPVS];	/* zeros: a node has no PVS row */
	static byte	scratch[PVSROW];
	mnode_t		*node = (mnode_t *) leaf;
	int		i = (int) (leaf - leafs);

	/* the walk taking a node for a leaf is a difference, not a crash */
	if (node >= nodes && node < nodes + NNODE_MAX)
	{
		logf_ ("PVS of node %d\n", (int) (node - nodes));
		return nodepvs;
	}
	logf_ ("PVS %d%s\n", i, model == &world ? "" : " (not the world model)");
	if (i < 0 || i >= nleafs)
	{
		fprintf (stderr, "harness bug: Mod_LeafPVS on something neither a node nor a leaf\n");
		abort ();
	}
	/* Like Mod_LeafPVS, overwrite the previous row on each lookup. */
	if (use_bigpvs)
		return bigpvs;
	memcpy (scratch, leafpvs[i], PVSROW);
	return scratch;
}

static void gen_plane (mplane_t *p)
{
	float	dot, off;
	int	k;

	if (chance (60))
	{
		k = irand (3);
		VectorClear (p->normal);
		p->normal[k] = irand (2) ? 1.0f : -1.0f;
	}
	else
	{
		p->normal[0] = frand (-1, 1);
		p->normal[1] = frand (-1, 1);
		p->normal[2] = frand (-1, 1);
	}
	dot = view[0] * p->normal[0] + view[1] * p->normal[1] + view[2] * p->normal[2];
	switch (irand (8))
	{
	case 0: off = 8.0f; break;
	case 1: off = -8.0f; break;
	case 2: off = jitter (8.0f); break;
	case 3: off = jitter (-8.0f); break;
	case 4: off = 0.0f; break;
	default: off = frand (-30, 30); break;
	}
	/* d = dot - dist: for the axial planes and the integer viewer below,
	 * exactly off */
	p->dist = dot - off;
	if (chance (1))
		p->dist = odd_float ();
}

static mnode_t *gen_node (int depth)
{
	mnode_t	*n;
	mleaf_t	*l;

	if (nnodes < NNODE_MAX && nleafs < NLEAF_MAX - 2 && (depth == 0 || chance (depth < 3 ? 70 : 35)))
	{
		n = &nodes[nnodes];
		memset (n, 0, sizeof (*n));
		n->contents = irand (3);	/* >= 0: a node */
		n->plane = &planes[nnodes];
		nnodes++;
		gen_plane (n->plane);
		n->children[0] = gen_node (depth + 1);
		n->children[1] = gen_node (depth + 1);
		return n;
	}
	if (nleafs >= NLEAF_MAX)
		return (mnode_t *) &leafs[irand (nleafs)];
	l = &leafs[nleafs++];
	memset (l, 0, sizeof (*l));
	switch (irand (6))
	{
	case 0: l->contents = CONTENTS_SOLID; break;
	case 1: l->contents = CONTENTS_WATER; break;
	case 2: l->contents = CONTENTS_SLIME - irand (3); break;
	default: l->contents = CONTENTS_EMPTY; break;
	}
	return (mnode_t *) l;
}

static void gen_world (void)
{
	int	i, j;

	for (i = 0; i < 3; i++)
		view[i] = chance (70) ? (float) (irand (8001) - 4000) : frand (-4000, 4000);
	nnodes = nleafs = 0;
	memset (&world, 0, sizeof (world));
	world.nodes = gen_node (chance (5) ? 9 : 0);
	world.numleafs = chance (10) ? irand (8) : irand (401);
	for (i = 0; i < nleafs; i++)
		for (j = 0; j < PVSROW; j++)
			leafpvs[i][j] = chance (50) ? 0 : (byte) rnd ();
	sv.worldmodel = &world;
	use_bigpvs = 0;
}

/* --- the edicts --------------------------------------------------------------- */

static edict_t	ents[NE_MAX];
static int	ne;

static float gen_angle (void)
{
	static const int steps[] = { 16, 32, 256 };
	int	s = steps[irand (3)];

	switch (irand (6))
	{
	case 0: return odd_float ();
	case 1: return frand (-1e6f, 1e6f);
	case 2: return jitter ((float) (irand (2 * s * 3 + 1) - s * 3) * 360.0f / (float) s);
	default: return frand (-720, 720);
	}
}

static float gen_coord (void)
{
	switch (irand (8))
	{
	case 0: return odd_float ();
	case 1: return jitter ((float) (irand (17) - 8) * 1024.0f - 4096.0f);
	case 2: return frand (-1e5f, 1e5f);
	case 3: return (float) (irand (8193) - 4096);
	default: return frand (-4200, 4200);
	}
}

static float gen_scale (void)
{
	static const float edge[] = { 0.05f, 0.15f, 0.1f, 0.0f, 1.0f, 0.5f };
	switch (irand (5))
	{
	case 0: return odd_float ();
	case 1: case 2: return jitter (edge[irand (6)]);
	default: return frand (0, 3);
	}
}

static void gen_edicts (void)
{
	static const int pool[] = { -1, -1, 0, 1, 2, 3, 4, 5, 6 };
	int	i, mix;

	sv_magicmissmodel = pool[irand (9)];
	sv_ravenmodel = pool[irand (9)];
	sv_raven2model = pool[irand (9)];
	ne = chance (5) ? 0 : chance (40) ? irand (NE_MAX + 1) : irand (12);
	mix = irand (4);	/* 0: even, 1-3: lean on one kind */
	for (i = 0; i < ne; i++)
	{
		edict_t	*e = &ents[i];
		int	k = mix && chance (75) ? mix - 1 : irand (6);

		memset (e, 0, sizeof (*e));
		switch (k)
		{
		case 0: e->v.modelindex = (float) sv_magicmissmodel; break;
		case 1: e->v.modelindex = (float) sv_ravenmodel; break;
		case 2: e->v.modelindex = (float) sv_raven2model; break;
		case 3: e->v.modelindex = (float) irand (10); break;
		case 4: e->v.modelindex = chance (50) ? (float) irand (7) + 0.5f : jitter ((float) pool[irand (9)]); break;
		default: e->v.modelindex = odd_float (); break;
		}
		e->v.origin[0] = gen_coord ();
		e->v.origin[1] = gen_coord ();
		e->v.origin[2] = gen_coord ();
		e->v.angles[0] = gen_angle ();
		e->v.angles[1] = gen_angle ();
		e->v.angles[2] = gen_angle ();
		e->v.scale = gen_scale ();
		e->v.frame = chance (10) ? odd_float () : chance (50) ? (float) irand (300) - 20 : frand (-20, 300);
	}
}

/* --- running a side ----------------------------------------------------------- */

static void begin (int s)
{
	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	fatal_hit[s] = 0;
}

static byte *fatbuf (int s)
{
	return s == SIDE_C ? c_fatpvs : s == SIDE_F ? f_fatpvs : SvEntsHw_FatPvs ();
}

/* SV_FatPVS on one side; 0 if it returned its own buffer */
static int fat_side (int s)
{
	vec3_t	org;
	byte	*ret = NULL;

	begin (s);
	VectorCopy (view, org);
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
		ret = s == SIDE_C ? c_SV_FatPVS (org) : s == SIDE_F ? f_SV_FatPVS (org) : SV_FatPVS (org);
	fatal_armed = 0;
	if (!fatal_hit[s] && ret != fatbuf (s))
		return 1;
	return 0;
}

static sizebuf_t	msgs[3];
static byte		msgdata[3][MSGMAX];
static byte		msginit[MSGMAX];
static sizebuf_t	msgproto;

static void clear_lists (int s)
{
	if (s == SIDE_C)
		c_nummissiles = c_numravens = c_numraven2s = 0;
	else if (s == SIDE_F)
		f_nummissiles = f_numravens = f_numraven2s = 0;
	else
		SV_ClearPackedEntities ();
}

/* offer every edict, then emit once or twice */
static void packed_side (int s, int twice, int *rets)
{
	int	i;

	begin (s);
	clear_lists (s);
	for (i = 0; i < ne; i++)
		rets[i] = s == SIDE_C ? c_SV_AddMissileUpdate (&ents[i])
			: s == SIDE_F ? f_SV_AddMissileUpdate (&ents[i])
			: SV_AddMissileUpdate (&ents[i]);
	msgs[s] = msgproto;
	msgs[s].data = msgdata[s];
	memcpy (msgdata[s], msginit, MSGMAX);
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
	{
		for (i = 0; i <= twice; i++)
		{
			if (s == SIDE_C)
				c_SV_EmitPackedEntities (&msgs[s]);
			else if (s == SIDE_F)
				f_SV_EmitPackedEntities (&msgs[s]);
			else
				SV_EmitPackedEntities (&msgs[s]);
		}
	}
	fatal_armed = 0;
}

static void gen_msg (void)
{
	int	i;

	memset (&msgproto, 0, sizeof (msgproto));
	msgproto.name = "harness";
	msgproto.maxsize = chance (70) ? 400 + irand (MSGMAX - 400 + 1) : irand (400);
	msgproto.cursize = chance (60) ? irand (16) : irand (msgproto.maxsize + 1);
	if (msgproto.cursize > msgproto.maxsize)
		msgproto.cursize = msgproto.maxsize;
	msgproto.allowoverflow = chance (30);
	msgproto.overflowed = chance (5);
	for (i = 0; i < MSGMAX; i++)
		msginit[i] = (byte) rnd ();
}

/* --- comparing -------------------------------------------------------------- */

static long	mismatches;

static void mismatch (long i, const char *what)
{
	mismatches++;
	if (mismatches <= 10)
	{
		printf ("MISMATCH case #%ld: %s\n", i, what);
		printf ("    C    \"%.400s\"\n    Rust \"%.400s\"\n", logs[SIDE_C], logs[SIDE_RUST]);
	}
}

static int same_fat (int a, int b)
{
	return fatal_hit[a] == fatal_hit[b]
		&& !memcmp (fatbuf (a), fatbuf (b), MAX_MAP_LEAFS/8)
		&& loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

static int same_packed (int a, int b, const int *ra, const int *rb)
{
	return !memcmp (ra, rb, sizeof (int) * (size_t) ne)
		&& fatal_hit[a] == fatal_hit[b]
		&& msgs[a].cursize == msgs[b].cursize
		&& msgs[a].overflowed == msgs[b].overflowed
		&& !memcmp (msgdata[a], msgdata[b], (size_t) msgproto.maxsize)
		&& loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

/* --- outcomes ----------------------------------------------------------------- */

enum {
	O_FAT, O_FAT_SOLID, O_FAT_BOTH, O_FAT_LEAF,
	O_PACKED, O_MISSILES, O_RAVENS, O_RAVEN2_ONLY, O_RAVEN_ONLY,
	O_FULL_MISSILES, O_FULL_RAVENS, O_FULL_RAVEN2S, O_ICE, O_NOT_ADDED,
	O_EMPTY, O_OVERFLOWED, O_FATAL, O_TWICE,
	O_NUM
};
static const char *outcome_names[O_NUM] = {
	"fat", "fat_solid", "fat_both", "fat_leaf",
	"packed", "missiles", "ravens", "raven2_only", "raven_only",
	"full_missiles", "full_ravens", "full_raven2s", "ice", "not_added",
	"empty", "overflowed", "fatal", "twice"
};
static long	outcomes[O_NUM];

static void tally_fat (void)
{
	const char	*p = logs[SIDE_C];
	int		i;

	outcomes[O_FAT]++;
	if (strstr (p, "PVS "))
		outcomes[O_FAT_LEAF]++;
	for (i = 0; i < nnodes; i++)
	{
		float d = DotProduct (view, planes[i].normal) - planes[i].dist;
		if (d >= -8 && d <= 8)
		{
			outcomes[O_FAT_BOTH]++;
			break;
		}
	}
	for (i = 0; i < nleafs; i++)
		if (leafs[i].contents == CONTENTS_SOLID)
		{
			outcomes[O_FAT_SOLID]++;
			break;
		}
}

static void tally_packed (int twice, const int *rets)
{
	int	i, nm = 0, nr = 0, nr2 = 0, ice = 0;

	outcomes[O_PACKED]++;
	for (i = 0; i < ne; i++)
	{
		float mi = ents[i].v.modelindex;
		if (!rets[i])
			outcomes[O_NOT_ADDED]++;
		else if (mi == sv_magicmissmodel)
		{
			nm++;
			ice += fabs (ents[i].v.scale - 0.1) < 0.05;
		}
		else if (mi == sv_ravenmodel)
			nr++;
		else
			nr2++;
	}
	if (nm)
		outcomes[O_MISSILES]++;
	if (nr || nr2)
		outcomes[O_RAVENS]++;
	if (!nr && nr2)
		outcomes[O_RAVEN2_ONLY]++;
	if (nr && !nr2)
		outcomes[O_RAVEN_ONLY]++;
	if (!nm && !nr && !nr2)
		outcomes[O_EMPTY]++;
	if (nm > 32)
		outcomes[O_FULL_MISSILES]++;
	if (nr > 32)
		outcomes[O_FULL_RAVENS]++;
	if (nr2 > 32)
		outcomes[O_FULL_RAVEN2S]++;
	if (ice)
		outcomes[O_ICE]++;
	if (twice)
		outcomes[O_TWICE]++;
	if (fatal_hit[SIDE_C])
		outcomes[O_FATAL]++;
	else if (msgs[SIDE_C].overflowed && !msgproto.overflowed)
		outcomes[O_OVERFLOWED]++;
}

/* --- the directed cases ------------------------------------------------------- */

/* At either edge both branches must contribute, in front-to-back order.
 * The second split visits the first leaf again after a different scratch row. */
static void directed_split (long i, float distance, int solid)
{
	int j;

	VectorClear (view);
	view[0] = distance;
	memset (&world, 0, sizeof (world));
	world.nodes = nodes;
	world.numleafs = nleafs = 2;
	sv.worldmodel = &world;
	for (j = 0; j < 2; j++)
	{
		leafs[j].contents = solid ? CONTENTS_SOLID : CONTENTS_EMPTY;
		memset (leafpvs[j], 1 << j, PVSROW);
		memset (&planes[j], 0, sizeof (planes[j]));
		planes[j].normal[j] = 1;
		nodes[j].contents = 0;
		nodes[j].plane = &planes[j];
		nodes[j].children[0] = (mnode_t *) &leafs[j];
	}
	nodes[0].children[1] = &nodes[1];
	nodes[1].children[1] = (mnode_t *) &leafs[0];
	memset (c_fatpvs, 0xa5, sizeof (c_fatpvs));
	memset (SvEntsHw_FatPvs (), 0xa5, sizeof (c_fatpvs));
	if ((fat_side (SIDE_C) | fat_side (SIDE_RUST)) || fatal_hit[SIDE_C]
	    || !same_fat (SIDE_C, SIDE_RUST) || c_fatpvs[0] != (solid ? 0 : 3)
	    || strcmp (logs[SIDE_C], solid ? "" : "PVS 0\nPVS 1\nPVS 0\n"))
		mismatch (i, "directed: repeated leaf at split boundary or solid-only tree");
}

/* numleafs at the buffer's edge: both sides, all 8191 bytes */
static void directed_full (long i)
{
	int	j;

	rng = 0x9e3779b97f4a7c15ull;
	gen_world ();
	world.numleafs = MAX_MAP_LEAFS - 31;	/* (65504 + 31) >> 3 == 8191 */
	use_bigpvs = 1;
	for (j = 0; j < BIGPVS; j++)
		bigpvs[j] = (byte) rnd ();
	for (j = 0; j < MAX_MAP_LEAFS/8; j++)
		c_fatpvs[j] = f_fatpvs[j] = SvEntsHw_FatPvs ()[j] = (byte) rnd ();
	if (fat_side (SIDE_C) | fat_side (SIDE_RUST))
		mismatch (i, "directed: the largest fat PVS, a side returned another buffer");
	else if (!same_fat (SIDE_C, SIDE_RUST))
		mismatch (i, "directed: the largest fat PVS differs");
	else if (fatal_hit[SIDE_C] || !strstr (logs[SIDE_C], "PVS "))
		mismatch (i, "directed: the largest fat PVS never read a leaf");
	use_bigpvs = 0;
}

/* numleafs past the buffer: the Rust alone, which must stop with SV_Error
 * before it writes a byte */
static void directed_past (long i, int numleafs)
{
	static byte	before[MAX_MAP_LEAFS/8];
	char		want[128];
	int		j;

	rng = 0x2545f4914f6cdd1dull + (uint64_t) numleafs;
	gen_world ();
	world.numleafs = numleafs;
	for (j = 0; j < MAX_MAP_LEAFS/8; j++)
		before[j] = SvEntsHw_FatPvs ()[j] = (byte) rnd ();
	fat_side (SIDE_RUST);
	snprintf (want, sizeof (want),
		"SV_Error: SV_FatPVS: %i fat PVS bytes, more than the %i there is room for\n",
		(int) ((unsigned) numleafs + 31u) >> 3, MAX_MAP_LEAFS/8);
	if (!fatal_hit[SIDE_RUST] || strcmp (logs[SIDE_RUST], want))
	{
		mismatches++;
		printf ("MISMATCH directed numleafs %d: want \"%s\", Rust \"%s\"\n", numleafs, want, logs[SIDE_RUST]);
	}
	else if (memcmp (before, SvEntsHw_FatPvs (), MAX_MAP_LEAFS/8))
	{
		mismatches++;
		printf ("MISMATCH directed numleafs %d: the fat PVS was written before the SV_Error\n", numleafs);
	}
	(void) i;
}

/* --- main --------------------------------------------------------------------- */

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm_fat = 0, fm_packed = 0, fm_bytes = 0;
	long	fin_fat = 0, fin_packed = 0, fm_fin_fat = 0, fm_fin_packed = 0;
	int	fat_nonfinite;
	int	rc[NE_MAX], rf[NE_MAX], rr[NE_MAX];
	int	j;

	if (SvEntsHw_TargetFacts.fatpvs_size != MAX_MAP_LEAFS/8)
	{
		printf ("sv_ents_hw differential harness (hw): FAIL, the facts table's fat PVS size is %zu\n",
			SvEntsHw_TargetFacts.fatpvs_size);
		return 1;
	}

	for (i = 0; i < ncases; i++)
	{
		int	twice;

		rng = 0x853c49e6748fea9bull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();

		/* the fat PVS */
		nonfinite = 0;
		gen_world ();
		fat_nonfinite = nonfinite;
		for (j = 0; j < PVSROW + 8; j++)
			c_fatpvs[j] = f_fatpvs[j] = SvEntsHw_FatPvs ()[j] = (byte) rnd ();
		if (fat_side (SIDE_C) | fat_side (SIDE_F) | fat_side (SIDE_RUST))
			mismatch (i, "SV_FatPVS returned another buffer");
		else if (fatal_hit[SIDE_C])
			mismatch (i, "harness bug: the C fat PVS ended in a fatal call");
		else if (!same_fat (SIDE_C, SIDE_RUST))
			mismatch (i, "the fat PVS (buffer or Mod_LeafPVS calls)");
		else
			tally_fat ();
		if (!fat_nonfinite)
			fin_fat++;
		if (!same_fat (SIDE_C, SIDE_F))
		{
			fm_fat++;
			fm_fin_fat += !fat_nonfinite;
		}

		/* the packed updates */
		nonfinite = 0;
		gen_edicts ();
		fin_packed += !nonfinite;
		gen_msg ();
		twice = chance (15);
		packed_side (SIDE_C, twice, rc);
		packed_side (SIDE_F, twice, rf);
		packed_side (SIDE_RUST, twice, rr);
		if (!same_packed (SIDE_C, SIDE_RUST, rc, rr))
		{
			char	what[160];

			if (memcmp (rc, rr, sizeof (int) * (size_t) ne))
				snprintf (what, sizeof (what), "SV_AddMissileUpdate's answers");
			else if (fatal_hit[SIDE_C] != fatal_hit[SIDE_RUST])
				snprintf (what, sizeof (what), "a fatal call: one side died and the other did not");
			else if (msgs[SIDE_C].cursize != msgs[SIDE_RUST].cursize || msgs[SIDE_C].overflowed != msgs[SIDE_RUST].overflowed)
				snprintf (what, sizeof (what), "cursize/overflowed: C %d/%d, Rust %d/%d",
					msgs[SIDE_C].cursize, msgs[SIDE_C].overflowed,
					msgs[SIDE_RUST].cursize, msgs[SIDE_RUST].overflowed);
			else if (memcmp (msgdata[SIDE_C], msgdata[SIDE_RUST], (size_t) msgproto.maxsize))
			{
				int at = 0;
				while (msgdata[SIDE_C][at] == msgdata[SIDE_RUST][at])
					at++;
				snprintf (what, sizeof (what), "message byte %d: C %d, Rust %d", at,
					msgdata[SIDE_C][at], msgdata[SIDE_RUST][at]);
			}
			else
				snprintf (what, sizeof (what), "the console log");
			mismatch (i, what);
		}
		else
			tally_packed (twice, rc);
		if (!same_packed (SIDE_C, SIDE_F, rc, rf))
		{
			fm_packed++;
			fm_fin_packed += !nonfinite;
			for (j = 0; j < msgproto.maxsize; j++)
				fm_bytes += msgdata[SIDE_C][j] != msgdata[SIDE_F][j];
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	directed_split (i, 8.0f, 0);
	directed_split (i, -8.0f, 0);
	directed_split (i, 0.0f, 1);
	directed_full (i);
	directed_past (i, MAX_MAP_LEAFS - 30);	/* 65505: 8192 bytes */
	directed_past (i, MAX_MAP_LEAFS);
	directed_past (i, -40);			/* negative: what a memset of ~2^64 bytes was */

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld fat PVS and %ld of %ld packed-update cases (%ld bytes); counted, not enforced\n",
		fm_fat, i, fm_packed, i, fm_bytes);
	printf ("engine flags: of those, with every input finite: %ld of %ld fat PVS, %ld of %ld packed-update cases\n",
		fm_fin_fat, fin_fat, fm_fin_packed, fin_packed);

	if (mismatches)
	{
		printf ("sv_ents_hw differential harness (hw): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_ents_hw differential harness (hw): PASS (%ld cases and 7 directed, byte for byte: the fat PVS and its Mod_LeafPVS calls, SV_AddMissileUpdate's answers, the message, cursize, overflowed, console and fatal calls)\n", i);
	return 0;
}
