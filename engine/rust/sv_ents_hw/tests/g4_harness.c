/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * g4_harness.c -- engine/rust/src/sv_ents_hw.rs against the C original of
 * HexenWorld's player and entity frame updates (sv_ents.c's
 * SV_WriteEntitiesToClient and SV_WritePlayersToClient, #469 slice G4), in
 * one binary.
 *
 * run_g4_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/world_target.c and
 * engine/rust/sv_ents_hw_target.c compiled in, and links the C original
 * twice: c_*, built as plain IEEE C, which the Rust must match byte for byte,
 * and f_*, built with the engine's -O2 -ffast-math, whose differences from
 * c_* are counted and printed but not enforced (see sv_ents_hw.rs).  Both C
 * copies call the Rust slices G1 and G2 (the fat PVS, the packed lists, the
 * packet entity delta), as hwsv does; those have harnesses of their own, so
 * an -ffast-math difference counted here is the G4 code's alone.
 *
 * Each case, from one seed: a world of one node over two leafs (or one
 * leaf), its plane axial and a few units either side of the viewer's eye or
 * on it, each leaf with its own PVS row; 32 clients, most spawned, some
 * spectators (any nonzero int), each with an edict (its own, another's, or
 * the viewer's), a last usercmd and a localtime about sv.time (and past
 * every clamp); the viewer one of them, with a spec_track that is 0, a
 * client number or anything, any incoming sequence, and a delta frame that
 * is none, a recent one, the frame being built itself or any; up to 200
 * edicts, at a stride of sizeof (edict_t) plus 0 to 64 bytes of progs
 * fields, with leafs in and out of the PVS, models (the player models, the
 * missile and raven models, 0, an empty string), EF_NODRAW, effects past
 * the 32-bit range, scales and abslights across the byte conversions,
 * health either side of 0, HULL_CROUCH, and NaN and the infinities in a
 * fifth of the cases (two in five of those the infinities alone); in one
 * case in twelve the edicts are crowded (all drawn, modelled and in a full
 * PVS), so the 64-entity frame fills.  dmMode
 * is DM_SIEGE or not, and sv_globals.defLosses set or not; the viewer is a
 * dwarf or not.  sv_playermodel[0..4] are drawn per case (-1 included);
 * sv_playermodel[5] is 0, as SV_FindModelNumbers leaves it, except in a
 * tenth of the cases, where it is drawn too, so the port is seen to read it
 * rather than assume 0.  sv_alpha_field_ofs is -1, a field of entvars_t or
 * one past it.  The message is a sizebuf of random size, fill and
 * allowoverflow, so SZ_GetSpace's overflow and its Sys_Error are reached,
 * and EDICT_NUM's bound sometimes stops the call at edict 33 or in
 * SV_EmitPacketEntities.
 *
 * Compared: whether a fatal call ended it and its text, cursize, the
 * overflowed flag, every byte of the buffer up to maxsize, every
 * Mod_LeafPVS, EDICT_NUM, PR_GetString, SV_ModelIndex and console call in
 * order, and the whole client_frame_t being built (its initial bytes are
 * random, so a member not written shows).  After the three runs, every
 * client's members before frames[], the viewer's whole client_t and the
 * edicts must be as they were.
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
void	c_SV_WriteEntitiesToClient (client_t *client, sizebuf_t *msg);
void	f_SV_WriteEntitiesToClient (client_t *client, sizebuf_t *msg);

/* the engine's storage */
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
sizebuf_t	net_message;
cvar_t		dmMode;
int		pr_edict_size;
int		sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;

#define NE_MAX		200	/* sv.num_edicts at most */
#define NE_ARENA	256	/* edicts generated: frames name some past num_edicts */
#define EXTRA_MAX	64	/* progs field bytes past entvars_t */
#define STRIDE_MAX	(sizeof (edict_t) + EXTRA_MAX)
#define PVSROW		64	/* > (400 + 31) >> 3 */
#define MSGMAX		8192
#define LOGMAX		65536
#define NSTR		24
#define STRMAX		48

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
static void fill_random (void *dst, size_t n)
{
	byte	*p = dst;
	uint32_t	r;

	for (; n >= 4; n -= 4, p += 4)
	{
		r = rnd ();
		memcpy (p, &r, 4);
	}
	for (; n; n--)
		*p++ = (byte) rnd ();
}

/* per case: whether the generators may hand out NaN and infinities (2:
 * infinities only), and whether they did */
static int	allow_nonfinite, nonfinite, has_nan;

static float bits_float (uint32_t u)
{
	float	f;
	memcpy (&f, &u, sizeof (f));
	return f;
}

static float note (float f)
{
	nonfinite |= isnan (f) || isinf (f);
	has_nan |= isnan (f);
	return f;
}

static float odd_float (void)
{
	switch (allow_nonfinite == 2 ? 3 + irand (2) : irand (5))
	{
	case 0: return NAN;
	case 1: return -NAN;
	case 2: return bits_float (0x7f800001u | (rnd () & 0x3fffff));
	case 3: return INFINITY;
	default: return -INFINITY;
	}
}

/* a float from `pool', or uniform in [lo, hi), or (when allowed) NaN or an
 * infinity */
static float pick (const float *pool, int n, float lo, float hi)
{
	if (allow_nonfinite && chance (6))
		return note (odd_float ());
	if (chance (25))
		return frand (lo, hi);
	return pool[irand (n)];
}
#define PICK(pool, lo, hi)	pick (pool, (int) (sizeof (pool) / sizeof (pool[0])), lo, hi)

static const float	p_small[] = { 0.0f, -0.0f, 1.0f, 2.0f, 7.0f, 15.0f, 31.0f, 100.0f, 255.0f, 256.0f, 300.0f, -1.0f, 0.5f, -0.5f };
static const float	p_scale[] = { 0.0f, -0.0f, 1.0f, 0.1f, 0.5f, 2.55f, 2.56f, 2.5f, -1.0f, -0.01f, 1e8f, -1e8f, 21474836.0f, 21474837.0f, 1.0000001f };
static const float	p_light[] = { 0.0f, -0.0f, 1.0f, 0.5f, 0.25f, 1.003f, -1.0f, 8421504.0f, 8421505.0f, 1e9f };
static const float	p_alpha[] = { 0.0f, -0.0f, 1.0f, 0.5f, 0.001f, -0.5f, 2.0f, 0.998f, 0.99999f, 1e-9f, 3e38f };
static const float	p_coord[] = { 0.0f, -0.0f, 4095.0f, -4096.0f, 4096.5f, 0.0625f, -0.0625f, 1e6f, -1e6f, 2.7e8f, 3e9f };
static const float	p_vel[] = { 0.0f, 0.0f, -0.0f, 1.0f, -1.0f, 320.0f, -320.0f, 32767.0f, 32768.0f, -32769.0f, 3e9f, 0.4f };
static const float	p_effects[] = { 0.0f, 0.0f, 0.0f, 1.0f, 128.0f, 255.0f, 256.0f, 257.0f, 65535.0f, 65536.0f, 4096.0f, 2.5f,
	-1.0f, -256.0f, 2147483648.0f, 2147483904.0f, -2147483904.0f, 4294967040.0f, 549755813888.0f, 9.3e18f, -9.3e18f, 1e30f };
static const float	p_health[] = { 0.0f, -0.0f, 1.0f, 100.0f, -1.0f, -50.0f, 1e-30f, -1e-30f };
static const float	p_sound[] = { 0.0f, 0.0f, 0.0f, 1.0f, 17.0f, 255.0f, 32767.0f, 65535.0f, -1.0f, 3e9f };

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

/* "<tag> <n>\n" without printf: the hundreds of EDICT_NUM, PR_GetString and
 * Mod_LeafPVS calls a case makes are most of its time otherwise */
static void log_num (const char *tag, int n)
{
	char		buf[48], *p = buf + sizeof (buf);
	unsigned	u = n < 0 ? 0u - (unsigned) n : (unsigned) n;
	size_t		tl = strlen (tag), len;

	*--p = '\n';
	do
		*--p = (char) ('0' + u % 10);
	while (u /= 10);
	if (n < 0)
		*--p = '-';
	*--p = ' ';
	p -= tl;
	memcpy (p, tag, tl);
	len = (size_t) (buf + sizeof (buf) - p);
	if (loglen[side] + len >= LOGMAX)
		return;
	memcpy (logs[side] + loglen[side], p, len);
	loglen[side] += len;
	logs[side][loglen[side]] = 0;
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

/* the rest of the module's callees, which this slice never reaches */
void *Hunk_AllocName (int size, const char *name)	{ (void) size; (void) name; abort (); }
int ED_NumFieldDefs (void)			{ abort (); }
ddef_t *ED_FieldDefAt (int i)			{ (void) i; abort (); }

/* the world: one node over two leafs */
static qmodel_t	world;
static mnode_t	node;
static mleaf_t	leafs[2];
static mplane_t	plane;
static byte	leafpvs[2][PVSROW];

byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	int	k = (int) (leaf - leafs);

	log_num (model == &world ? "PVS" : "PVS?", k);
	if (k < 0 || k > 1)
	{
		fprintf (stderr, "harness bug: Mod_LeafPVS on something not a leaf\n");
		abort ();
	}
	return leafpvs[k];
}

/* the edicts */
static byte	arena[NE_ARENA * STRIDE_MAX] __attribute__ ((aligned (16)));
static int	max_edicts;	/* EDICT_NUM's bound, sv_max_edicts */
static int	gen_n;		/* edicts generated this case */
static int	crowded;	/* a case of many drawn, visible edicts: the frame fills */

static edict_t *edict_at (int n)	{ return (edict_t *) (arena + (size_t) n * (size_t) pr_edict_size); }

edict_t *EDICT_NUM (int n)
{
	log_num ("EDICT", n);
	if (n < 0 || n >= max_edicts)
		SV_Error ("EDICT_NUM: bad number %i", n);
	return edict_at (n);
}

/* the strings: 0 is "", 1 and 2 empty too, the rest model names */
static char	strs[NSTR][STRMAX];

const char *PR_GetString (int num)
{
	/* no case hands out an index past the table, so one in the log is a
	 * side reading the wrong bytes: a difference, not an abort */
	if (num < 0 || num >= NSTR)
	{
		log_num ("STR-OUT-OF-RANGE", num);
		return "out of range";
	}
	log_num ("STR", num);
	return strs[num];
}

static void gen_strings (void)
{
	static const char *names[] = { "models/paladin.mdl", "models/ball.mdl", "progs/s.mdl", "models/x1.mdl",
		"models/torch.mdl", "abcd", "models/a.spr", "maps/m.bsp" };
	int	i;

	for (i = 0; i < 3; i++)
		strs[i][0] = 0;
	for (i = 3; i < NSTR; i++)
		snprintf (strs[i], STRMAX, "%s", names[irand ((int) (sizeof (names) / sizeof (names[0])))]);
}

/* SV_WriteDelta's lookup of an FL_CLASS_DEPENDENT model: any name but one
 * ending "x1.mdl" (with its class digit) is precached */
int SV_ModelIndex (const char *name)
{
	size_t	len = strlen (name);

	logf_ ("MODEL \"%s\"\n", name);
	if (len >= 6 && !strcmp (name + len - 5, "1.mdl") && name[len - 6] == 'x')
		SV_Error ("%s: model %s not precached", "SV_ModelIndex", name);
	return (int) ((len * 37 + (unsigned char) name[0] + (unsigned char) name[len ? len - 5 : 0]) % 600);
}

/* --- the case ---------------------------------------------------------------- */

static client_t		*viewer;
static int		viewer_num, target, from_frame;
static float		defLosses_storage;
static float		eye[3];

static void put_v (edict_t *e, size_t ofs, float f)	{ memcpy ((byte *) &e->v + ofs, &f, sizeof (f)); }
#define V(f)	offsetof (entvars_t, f)

static void gen_world (void)
{
	int	axis, i, j;
	static const float offs[] = { -20.0f, -8.5f, -8.0f, -7.75f, 0.0f, 7.75f, 8.0f, 8.5f, 20.0f };

	memset (&world, 0, sizeof (world));
	memset (&node, 0, sizeof (node));
	memset (leafs, 0, sizeof (leafs));
	memset (&plane, 0, sizeof (plane));
	axis = irand (3);
	plane.normal[axis] = 1.0f;
	plane.dist = eye[axis] + offs[irand ((int) (sizeof (offs) / sizeof (offs[0])))];
	node.contents = 0;
	node.plane = &plane;
	node.children[0] = (mnode_t *) &leafs[0];
	node.children[1] = (mnode_t *) &leafs[1];
	for (i = 0; i < 2; i++)
		leafs[i].contents = chance (10) ? CONTENTS_SOLID : CONTENTS_EMPTY;
	world.nodes = chance (10) ? (mnode_t *) &leafs[0] : &node;
	world.numleafs = chance (5) ? irand (8) : 64 + irand (337);
	for (i = 0; i < 2; i++)
		for (j = 0; j < PVSROW; j++)
			leafpvs[i][j] = crowded ? 0xff : chance (30) ? 0 : chance (30) ? 0xff : (byte) rnd ();
	sv.worldmodel = &world;
}

/* an edict's leafs: mostly inside the world's numleafs, now and then past
 * it (the fat PVS bytes the call did not clear) */
static void gen_leafs (edict_t *e)
{
	int	i, n;

	switch (irand (20))
	{
	case 0: n = 0; break;
	case 1: n = -1 - irand (2); break;
	case 2: n = MAX_ENT_LEAFS; break;
	default: n = 1 + irand (4); break;
	}
	e->num_leafs = n;
	/* only the leafs the test reads; the rest stay as gen_edict zeroed them */
	for (i = 0; i < n; i++)
		e->leafnums[i] = chance (95) ? irand (world.numleafs > 0 ? world.numleafs : 1) : irand (8 * (MAX_MAP_LEAFS / 8));
}

static float gen_modelindex (int e)
{
	switch (irand (e >= 1 && e <= MAX_CLIENTS ? 4 : 8))
	{
	case 0: return (float) sv_playermodel[irand (MAX_PLAYER_CLASS)];
	case 1: return (float) sv_playermodel[irand (MAX_PLAYER_CLASS)];
	case 2: return chance (50) ? 0.0f : chance (50) ? -0.0f : (float) (1 + irand (300));
	case 3: return (float) (1 + irand (300));
	case 4: return (float) (chance (34) ? sv_magicmissmodel : chance (50) ? sv_ravenmodel : sv_raven2model);
	case 5: return allow_nonfinite && chance (20) ? note (odd_float ()) : (float) irand (5) + (chance (10) ? 0.5f : 0.0f);
	default: return (float) (1 + irand (300));
	}
}

static void gen_edict (int e)
{
	edict_t		*ed = edict_at (e);
	byte		*extra = (byte *) &ed->v + sizeof (entvars_t);
	int		i;

	memset (ed, 0, (size_t) pr_edict_size);
	gen_leafs (ed);
	put_v (ed, V(modelindex), crowded && chance (90) ? (float) (301 + irand (100)) : gen_modelindex (e));
	{
		int	m = !crowded && chance (8) ? irand (3) : 3 + irand (NSTR - 3);
		memcpy ((byte *) &ed->v + V(model), &m, sizeof (m));
	}
	put_v (ed, V(effects), !crowded && chance (12) ? (float) (EF_NODRAW | (chance (50) ? irand (256) : 0)) : PICK (p_effects, -70000.0f, 70000.0f));
	for (i = 0; i < 3; i++)
	{
		ed->v.origin[i] = note (PICK (p_coord, -4096.0f, 4096.0f));
		ed->v.angles[i] = note (PICK (p_small, -360.0f, 360.0f));
		ed->v.velocity[i] = note (PICK (p_vel, -400.0f, 400.0f));
		ed->v.view_ofs[i] = note (chance (70) ? (i == 2 ? 22.0f : 0.0f) : frand (-30.0f, 30.0f));
	}
	ed->v.frame = note (PICK (p_small, 0.0f, 300.0f));
	ed->v.colormap = note (PICK (p_small, 0.0f, 300.0f));
	ed->v.skin = note (chance (30) ? 1.0f : PICK (p_small, 0.0f, 300.0f));
	ed->v.scale = note (PICK (p_scale, -3.0f, 3.0f));
	ed->v.drawflags = note (PICK (p_small, 0.0f, 300.0f));
	ed->v.abslight = note (PICK (p_light, -2.0f, 2.0f));
	ed->v.wpn_sound = note (PICK (p_sound, 0.0f, 300.0f));
	ed->v.health = note (PICK (p_health, -100.0f, 100.0f));
	ed->v.hull = note (chance (25) ? (float) HULL_CROUCH : (float) irand (6));
	ed->v.weaponframe = note (chance (40) ? 0.0f : PICK (p_small, 0.0f, 300.0f));
	ed->v.playerclass = (float) (chance (30) ? CLASS_DWARF : irand (8));
	ed->v.flags = chance (5) ? (float) FL_CLASS_DEPENDENT : 0.0f;
	/* the baseline: the state the edict would make now, nudged, or any */
	ed->baseline.number = e;
	ed->baseline.modelindex = chance (70) && !isnan (ed->v.modelindex) && fabsf (ed->v.modelindex) < 1e9f ? (int) ed->v.modelindex : irand (300);
	ed->baseline.frame = chance (70) ? 0 : irand (300);
	for (i = 0; i < 3; i++)
	{
		ed->baseline.origin[i] = chance (60) ? ed->v.origin[i] : frand (-4096, 4096);
		ed->baseline.angles[i] = chance (60) ? ed->v.angles[i] : frand (-360, 360);
	}
	ed->baseline.skinnum = irand (3);
	ed->baseline.scale = chance (50) ? 100 : irand (256);
	ed->baseline.alpha = (byte) (chance (70) ? 0 : rnd ());
	for (i = 0; i + 4 <= pr_edict_size - (int) sizeof (edict_t); i += 4)
	{
		float	a = note (PICK (p_alpha, -1.0f, 2.0f));
		memcpy (extra + i, &a, sizeof (a));
	}
}

static void gen_client (int j)
{
	client_t	*cl = &svs.clients[j];
	int		k;
	static const double	dt[] = { 0.0, 0.001, 0.0137, 0.1, 0.255, 0.2555, 0.256, 1.0, -0.001, -5.0, 3e6, -3e6 };

	switch (irand (10))
	{
	case 0: cl->state = cs_free; break;
	case 1: cl->state = (client_state_t) (1 + irand (2)); break;
	default: cl->state = cs_spawned; break;
	}
	cl->spectator = chance (85) ? 0 : chance (50) ? 1 : (int) rnd ();
	switch (irand (20))
	{
	case 0: cl->edict = edict_at (1 + irand (MAX_CLIENTS)); break;
	case 1: cl->edict = NULL; break;	/* replaced by the viewer's below */
	default: cl->edict = edict_at (j + 1); break;
	}
	cl->lastcmd.msec = (byte) rnd ();
	for (k = 0; k < 3; k++)
		cl->lastcmd.angles[k] = chance (30) ? 0.0f : note (PICK (p_small, -360.0f, 360.0f));
	cl->lastcmd.forwardmove = (short) (chance (40) ? 0 : (int) (rnd () & 0xffff) - 32768);
	cl->lastcmd.sidemove = (short) (chance (40) ? 0 : irand (801) - 400);
	cl->lastcmd.upmove = (short) (chance (60) ? 0 : irand (801) - 400);
	cl->lastcmd.buttons = (byte) rnd ();
	cl->lastcmd.impulse = (byte) rnd ();
	cl->lastcmd.light_level = (byte) rnd ();
	if (allow_nonfinite && chance (5))
		cl->localtime = (double) note (odd_float ());
	else
		cl->localtime = sv.time - dt[irand ((int) (sizeof (dt) / sizeof (dt[0])))] - (chance (50) ? (double) frand (0, 0.3f) : 0.0);
}

/* a frame of packet entities: ascending numbers, states near the edicts' */
static void gen_frame (packet_entities_t *pack)
{
	int	n = chance (10) ? 0 : chance (10) ? MAX_PACKET_ENTITIES : irand (MAX_PACKET_ENTITIES + 1);
	int	num = MAX_CLIENTS, i, k;

	pack->num_entities = 0;
	for (i = 0; i < n; i++)
	{
		entity_state_t	*s = &pack->entities[i];
		edict_t		*ed;

		num += 1 + (chance (70) ? 0 : irand (4));
		if (num >= gen_n)
			break;
		ed = edict_at (num);
		if (chance (60))
			*s = ed->baseline;
		else
		{
			memset (s, 0, sizeof (*s));
			s->modelindex = irand (300);
			s->frame = irand (4);
			for (k = 0; k < 3; k++)
			{
				s->origin[k] = ed->v.origin[k];
				s->angles[k] = ed->v.angles[k];
			}
			s->scale = 100;
			s->alpha = (byte) rnd ();
		}
		s->number = num;
		pack->num_entities++;
	}
}

static client_frame_t	target_init;
static sizebuf_t	msgproto;
static byte		msginit[MSGMAX];

static void gen_case (void)
{
	int	i, k;

	gen_strings ();
	sv.time = chance (10) ? 0 : (double) frand (0, 20000) + (double) rnd () / 4294967296.0;
	dmMode.integer = chance (40) ? DM_SIEGE : irand (5);
	sv_globals.defLosses = chance (60) ? &defLosses_storage : NULL;
	for (i = 0; i < 5; i++)
		sv_playermodel[i] = chance (10) ? -1 : 1 + irand (40);
	sv_playermodel[5] = chance (10) ? 1 + irand (40) : 0;
	sv_magicmissmodel = chance (10) ? -1 : 1 + irand (300);
	sv_ravenmodel = chance (10) ? -1 : 1 + irand (300);
	sv_raven2model = chance (10) ? -1 : 1 + irand (300);
	k = irand (100);
	sv_alpha_field_ofs = k < 30 ? -1 : k < 70 ? (int) (irand ((int) sizeof (entvars_t)) / 4) : -2;

	pr_edict_size = (int) sizeof (edict_t) + 8 * irand (EXTRA_MAX / 8 + 1);
	if (sv_alpha_field_ofs == -2)
		sv_alpha_field_ofs = pr_edict_size > (int) sizeof (edict_t)
			? (int) (sizeof (entvars_t) / 4) + irand ((pr_edict_size - (int) sizeof (edict_t)) / 4)
			: -1;
	k = irand (100);
	crowded = chance (8);
	if (crowded)
		k = 99;
	sv.num_edicts = k < 3 ? irand (MAX_CLIENTS + 2) : k < 8 ? MAX_CLIENTS + 1 + irand (4) : MAX_CLIENTS + 1 + irand (NE_MAX - MAX_CLIENTS);
	max_edicts = chance (3) ? irand (MAX_CLIENTS + 2) : chance (90) ? NE_ARENA : sv.num_edicts + irand (NE_ARENA - sv.num_edicts + 1);
	gen_n = sv.num_edicts + 24 < NE_ARENA ? sv.num_edicts + 24 : NE_ARENA;
	if (gen_n < MAX_CLIENTS + 2)
		gen_n = MAX_CLIENTS + 2;
	for (i = 0; i < gen_n; i++)
		gen_edict (i);

	for (i = 0; i < MAX_CLIENTS; i++)
		gen_client (i);
	viewer_num = irand (MAX_CLIENTS);
	viewer = &svs.clients[viewer_num];
	if (!viewer->edict)
		viewer->edict = edict_at (viewer_num + 1);
	for (i = 0; i < MAX_CLIENTS; i++)
		if (!svs.clients[i].edict)
			svs.clients[i].edict = viewer->edict;
	k = irand (10);
	viewer->spec_track = k < 6 ? 0 : k < 9 ? irand (MAX_CLIENTS + 2) : (int) rnd ();
	viewer->netchan.incoming_sequence = chance (80) ? irand (100000) : (int) rnd ();
	k = irand (10);
	viewer->delta_sequence = k < 3 ? -1
		: k < 7 ? viewer->netchan.incoming_sequence - 1 - irand (3)
		: k < 8 ? viewer->netchan.incoming_sequence - 64 * irand (2)
		: (int) rnd ();
	viewer->protocol = chance (50) ? PROTOCOL_VERSION_HEXENWAIL_1 : PROTOCOL_VERSION_HEXENWAIL_1 - 1;
	viewer->playerclass = irand (8);
	target = viewer->netchan.incoming_sequence & UPDATE_MASK;
	from_frame = viewer->delta_sequence == -1 ? -1 : viewer->delta_sequence & UPDATE_MASK;
	for (i = 0; i < 3; i++)
		eye[i] = viewer->edict->v.origin[i] + viewer->edict->v.view_ofs[i];
	gen_world ();

	/* the frame being built starts as random bytes; the delta frame as a
	 * plausible one (when it is the same frame, as random bytes still) */
	if (from_frame >= 0 && from_frame != target)
		gen_frame (&viewer->frames[from_frame].entities);
	fill_random (&target_init, sizeof (target_init));
	target_init.entities.num_entities = irand (MAX_PACKET_ENTITIES + 1);
	if (from_frame == target)
	{
		/* a frame of ascending numbers, overwritten as it is read */
		for (i = 0; i < target_init.entities.num_entities; i++)
			target_init.entities.entities[i].number = MAX_CLIENTS + 1 + 2 * i;
	}

	memset (&msgproto, 0, sizeof (msgproto));
	msgproto.name = "harness";
	msgproto.maxsize = chance (65) ? MSGMAX : irand (3000);
	msgproto.cursize = chance (60) ? irand (16) : irand (msgproto.maxsize + 1);
	if (msgproto.cursize > msgproto.maxsize)
		msgproto.cursize = msgproto.maxsize;
	msgproto.allowoverflow = chance (40);
	msgproto.overflowed = chance (3);
	fill_random (msginit, MSGMAX);
}

/* --- running a side ----------------------------------------------------------- */

static sizebuf_t	msgs[3];
static byte		msgdata[3][MSGMAX];
static client_frame_t	frames_out[3];
static byte		fatpvs_fill;

static void run_side (int s)
{
	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	fatal_hit[s] = 0;
	viewer->frames[target] = target_init;
	msgs[s] = msgproto;
	msgs[s].data = msgdata[s];
	memcpy (msgdata[s], msginit, MSGMAX);
	/* past the bytes SV_FatPVS clears, the buffer reads as this case's */
	memset (SvEntsHw_FatPvs (), fatpvs_fill, SvEntsHw_TargetFacts.fatpvs_size);
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
	{
		if (s == SIDE_C)
			c_SV_WriteEntitiesToClient (viewer, &msgs[s]);
		else if (s == SIDE_F)
			f_SV_WriteEntitiesToClient (viewer, &msgs[s]);
		else
			SV_WriteEntitiesToClient (viewer, &msgs[s]);
	}
	fatal_armed = 0;
	frames_out[s] = viewer->frames[target];
}

static int same_side (int a, int b)
{
	return fatal_hit[a] == fatal_hit[b]
		&& loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a])
		&& msgs[a].cursize == msgs[b].cursize
		&& msgs[a].overflowed == msgs[b].overflowed
		&& !memcmp (msgdata[a], msgdata[b], (size_t) msgproto.maxsize)
		&& !memcmp (&frames_out[a], &frames_out[b], sizeof (client_frame_t));
}

/* what the calls must not write: every client's members before frames[], the
 * viewer's members after them and the frame it deltas from, and the edicts.
 * A frame other than those written instead of the one being built shows as
 * that frame left unwritten. */
#define FRAMES_END	(offsetof (client_t, frames) + sizeof (((client_t *) 0)->frames))
static byte		heads[MAX_CLIENTS][offsetof (client_t, frames)];
static byte		viewer_tail[sizeof (client_t) - FRAMES_END];
static client_frame_t	from_copy;
static byte		arena_copy[sizeof (arena)];

static void snapshot (void)
{
	int	i;

	for (i = 0; i < MAX_CLIENTS; i++)
		memcpy (heads[i], &svs.clients[i], sizeof (heads[i]));
	memcpy (viewer_tail, (byte *) viewer + FRAMES_END, sizeof (viewer_tail));
	if (from_frame >= 0)
		from_copy = viewer->frames[from_frame];
	memcpy (arena_copy, arena, (size_t) gen_n * (size_t) pr_edict_size);
}

static int untouched (void)
{
	int	i;

	for (i = 0; i < MAX_CLIENTS; i++)
		if (memcmp (heads[i], &svs.clients[i], sizeof (heads[i])))
			return 0;
	return !memcmp (viewer_tail, (byte *) viewer + FRAMES_END, sizeof (viewer_tail))
		&& (from_frame < 0 || from_frame == target
			|| !memcmp (&from_copy, &viewer->frames[from_frame], sizeof (from_copy)))
		&& !memcmp (arena_copy, arena, (size_t) gen_n * (size_t) pr_edict_size);
}

/* --- outcomes ----------------------------------------------------------------- */

enum {
	O_CASES, O_MESSAGE, O_SZFATAL, O_OVERFLOWED, O_EDICT_FATAL, O_EDICT33_FATAL, O_LOOP_EMPTY,
	O_PLAYERINFO, O_PLAYER_SOUND, O_SELF, O_SPECTATOR_REC, O_SPECTRACK, O_DWARF_SEES, O_NOT_VISIBLE,
	O_MSEC_CLAMP, O_MSEC_NEG, O_CORPSE, O_PM_ZERO, O_PM5, O_PM_MATCH, O_SIEGE_SKIN, O_STICKY,
	O_EFFECTS_LONG, O_DELTA, O_FULL, O_ALIAS, O_PACK_FULL, O_PACKED, O_ENTITY, O_NO_MODEL,
	O_EMPTY_MODEL, O_NODRAW_ENT, O_HIDDEN_ENT, O_NEG_LEAFS, O_ALPHA_FIELD, O_ALPHA_SET,
	O_ALPHA_PAST, O_PF0
};
#define O_NUM	(O_PF0 + 16)
static const char *outcome_names[O_NUM] = {
	"cases", "message", "sz_fatal", "overflowed", "edict_fatal", "edict33_fatal", "loop_empty",
	"playerinfo", "player_sound", "self", "spectator_rec", "spec_track", "dwarf_sees", "not_visible",
	"msec_clamp", "msec_neg", "corpse", "pm_zero", "pm5", "pm_match", "siege_skin", "sticky",
	"effects_long", "delta", "full", "alias", "pack_full", "packed", "entity", "no_model",
	"empty_model", "nodraw_ent", "hidden_ent", "neg_leafs", "alpha_field", "alpha_set",
	"alpha_past",
	"pf_msec", "pf_command", "pf_velocity1", "pf_velocity2", "pf_velocity3", "pf_model",
	"pf_skinnum", "pf_effects", "pf_weaponframe", "pf_dead", "pf_crouch", "pf_effects2",
	"pf_drawflags", "pf_scale", "pf_abslight", "pf_sound"
};
static long	outcomes[O_NUM];
static long	mismatches;

static int touches (const edict_t *e, const byte *pvs)
{
	int	i;

	for (i = 0; i < e->num_leafs; i++)
		if (pvs[e->leafnums[i] >> 3] & (1 << (e->leafnums[i] & 7)))
			break;
	return i != e->num_leafs;
}

static void fail_walk (long i, const char *why, int at, int end)
{
	printf ("harness bug: case #%ld: %s (at %d of %d)\n", i, why, at, end);
	mismatches++;
}

/* walk the C side's player records as a client would, then count the
 * entity side from the frame it built */
static void walk (long i)
{
	const byte	*p = msgdata[SIDE_C];
	const byte	*pvs = SvEntsHw_FatPvs ();
	int		at = msgproto.cursize, end = msgs[SIDE_C].cursize;
	int		siege = dmMode.integer == DM_SIEGE && sv_globals.defLosses;
	int		e, n, k, cand;
	const packet_entities_t	*pack = &frames_out[SIDE_C].entities;

	outcomes[O_MESSAGE]++;
	while (at < end && (p[at] == svc_playerinfo || p[at] == svc_player_sound))
	{
		int		j = p[at + 1], pflags, bits, size;
		client_t	*cl;
		edict_t		*ent;

		if (j >= MAX_CLIENTS)
		{
			fail_walk (i, "a player number past MAX_CLIENTS", at, end);
			return;
		}
		cl = &svs.clients[j];
		ent = cl->edict;
		if (p[at] == svc_player_sound)
		{
			outcomes[O_PLAYER_SOUND]++;
			at += 1 + 1 + 6 + 2;
			continue;
		}
		outcomes[O_PLAYERINFO]++;
		pflags = p[at + 2] | (p[at + 3] << 8);
		for (k = 0; k < 16; k++)
			if (pflags & (1 << k))
				outcomes[O_PF0 + k]++;
		if (ent == viewer->edict)
			outcomes[O_SELF]++;
		if (cl->spectator)
			outcomes[O_SPECTATOR_REC]++;
		/* sent though out of the PVS (or EF_NODRAW): the spec_track target,
		 * which skips the test, or a dwarf's view in siege */
		if (ent != viewer->edict && viewer->spec_track && viewer->spec_track - 1 == j
		 && (!touches (ent, pvs) || ((int) ent->v.effects & EF_NODRAW) || cl->spectator))
			outcomes[O_SPECTRACK]++;
		else if (ent != viewer->edict && ((int) ent->v.effects & EF_NODRAW))
			outcomes[O_DWARF_SEES]++;
		else if (ent != viewer->edict && (!touches (ent, pvs) || cl->spectator))
		{
			fail_walk (i, "a player out of sight was sent", at, end);
			return;
		}
		if ((pflags & PF_MSEC) && 1000 * (sv.time - cl->localtime) > 255)
			outcomes[O_MSEC_CLAMP]++;
		if ((pflags & PF_MSEC) && 1000 * (sv.time - cl->localtime) < 0)
			outcomes[O_MSEC_NEG]++;
		if ((pflags & PF_COMMAND) && ent->v.health <= 0)
			outcomes[O_CORPSE]++;
		if (!(pflags & PF_MODEL))
		{
			int	m;

			outcomes[O_PM_MATCH]++;
			for (m = 0; m < 5; m++)
				if (ent->v.modelindex == sv_playermodel[m])
					break;
			if (m == 5 && ent->v.modelindex == 0)
				outcomes[O_PM_ZERO]++;
			else if (m == 5)
				outcomes[O_PM5]++;
		}
		if (siege && ent->v.skin == 1 && !(pflags & PF_SKINNUM) && !cl->spectator)
		{
			outcomes[O_SIEGE_SKIN]++;
			if (pflags & PF_MODEL)
				outcomes[O_STICKY]++;
		}
		if ((pflags & PF_EFFECTS2) && fabsf (ent->v.effects) >= 2147483648.0f)
			outcomes[O_EFFECTS_LONG]++;

		size = 1 + 1 + 2 + 6 + 1;
		if (pflags & PF_MSEC)
			size++;
		if (pflags & PF_COMMAND)
		{
			if (at + size >= end)
			{
				fail_walk (i, "a usercmd past the end", at, end);
				return;
			}
			bits = p[at + size];
			size += 1 + 2 + ((bits & 1) ? 2 : 0) + ((bits & 2) ? 2 : 0);
			for (k = 2; k < 8; k++)
				size += (bits >> k) & 1;
		}
		for (k = 0; k < 3; k++)
			if (pflags & (PF_VELOCITY1 << k))
				size += 2;
		if (pflags & PF_MODEL)
			size += 2;
		size += !!(pflags & PF_SKINNUM) + !!(pflags & PF_EFFECTS) + !!(pflags & PF_EFFECTS2)
			+ !!(pflags & PF_WEAPONFRAME) + !!(pflags & PF_DRAWFLAGS) + !!(pflags & PF_SCALE)
			+ !!(pflags & PF_ABSLIGHT);
		if (pflags & PF_SOUND)
			size += 2;
		at += size;
	}
	if (at >= end || (p[at] != svc_packetentities && p[at] != svc_deltapacketentities))
	{
		fail_walk (i, "the player records do not end at the packet entities", at, end);
		return;
	}
	outcomes[p[at] == svc_deltapacketentities ? O_DELTA : O_FULL]++;
	/* the players the PVS test culled */
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		client_t	*cl = &svs.clients[k];

		if (cl->state == cs_spawned && cl->edict != viewer->edict && !cl->spectator
		 && !(viewer->spec_track && viewer->spec_track - 1 == k)
		 && !((int) cl->edict->v.effects & EF_NODRAW) && !touches (cl->edict, pvs))
			outcomes[O_NOT_VISIBLE]++;
	}
	if (from_frame == target)
		outcomes[O_ALIAS]++;

	/* the entity loop, as counted from the edicts: the candidates the C
	 * kept must be the frame it built, up to its 64 */
	cand = 0;
	for (e = MAX_CLIENTS + 1; e < sv.num_edicts; e++)
	{
		edict_t	*ent = edict_at (e);
		int	m;

		if (!ent->v.modelindex)
		{
			outcomes[O_NO_MODEL]++;
			continue;
		}
		memcpy (&m, (byte *) &ent->v + V(model), sizeof (m));
		if (!strs[m][0])
		{
			outcomes[O_EMPTY_MODEL]++;
			continue;
		}
		if ((int) ent->v.effects & EF_NODRAW)
		{
			outcomes[O_NODRAW_ENT]++;
			continue;
		}
		if (!touches (ent, pvs))
		{
			outcomes[O_HIDDEN_ENT]++;
			continue;
		}
		if (ent->num_leafs < 0)
			outcomes[O_NEG_LEAFS]++;
		if (ent->v.modelindex == sv_magicmissmodel || ent->v.modelindex == sv_ravenmodel
		 || ent->v.modelindex == sv_raven2model)
		{
			outcomes[O_PACKED]++;
			continue;
		}
		if (cand < MAX_PACKET_ENTITIES && pack->entities[cand].number != e)
		{
			fail_walk (i, "the frame does not hold the edicts the loop keeps", cand, pack->num_entities);
			return;
		}
		cand++;
	}
	n = cand < MAX_PACKET_ENTITIES ? cand : MAX_PACKET_ENTITIES;
	if (pack->num_entities != n)
	{
		fail_walk (i, "the frame's entity count", n, pack->num_entities);
		return;
	}
	outcomes[O_ENTITY] += n;
	if (cand > MAX_PACKET_ENTITIES)
		outcomes[O_PACK_FULL]++;
	if (sv_alpha_field_ofs >= 0 && n)
	{
		outcomes[O_ALPHA_FIELD]++;
		if (sv_alpha_field_ofs >= (int) (sizeof (entvars_t) / 4))
			outcomes[O_ALPHA_PAST]++;
		for (k = 0; k < n; k++)
			if (pack->entities[k].alpha != ENTALPHA_DEFAULT)
			{
				outcomes[O_ALPHA_SET]++;
				break;
			}
	}
}

static void tally (long i)
{
	outcomes[O_CASES]++;
	if (sv.num_edicts <= MAX_CLIENTS + 1)
		outcomes[O_LOOP_EMPTY]++;
	if (fatal_hit[SIDE_C])
	{
		if (strstr (logs[SIDE_C], "SZ_GetSpace"))
			outcomes[O_SZFATAL]++;
		if (strstr (logs[SIDE_C], "EDICT_NUM"))
		{
			outcomes[O_EDICT_FATAL]++;
			if (strstr (logs[SIDE_C], "bad number 33\n"))
				outcomes[O_EDICT33_FATAL]++;
		}
		return;
	}
	if (msgs[SIDE_C].overflowed)
	{
		if (!msgproto.overflowed)
			outcomes[O_OVERFLOWED]++;
		return;
	}
	walk (i);
}

/* --- main --------------------------------------------------------------------- */

static void mismatch (long i, const char *what)
{
	mismatches++;
	if (mismatches <= 10)
	{
		printf ("MISMATCH case #%ld: %s\n", i, what);
		printf ("    C    \"%.400s\"\n    Rust \"%.400s\"\n", logs[SIDE_C], logs[SIDE_RUST]);
	}
}

/* Unlike H2, a full list with no matching bit is culled. Exercise the
 * C loop's negative-count result and a match after a miss in the same frame. */
static void directed_visibility (long i)
{
	static const int counts[] = { 0, -1, MAX_ENT_LEAFS, 2, 1 };
	const int first = MAX_CLIENTS + 1;
	const packet_entities_t *pack = &frames_out[SIDE_RUST].entities;
	int j;

	rng = 0x6a09e667f3bcc908ull;
	allow_nonfinite = 0;
	gen_case ();
	for (j = 0; j < MAX_CLIENTS; j++)
		svs.clients[j].state = cs_free;
	viewer->delta_sequence = -1;
	msgproto.cursize = msgproto.overflowed = 0;
	msgproto.maxsize = MSGMAX;
	world.numleafs = 16;
	world.nodes = (mnode_t *) &leafs[0];
	leafs[0].contents = CONTENTS_EMPTY;
	memset (leafpvs[0], 0, sizeof (leafpvs[0]));
	leafpvs[0][1] = 2;
	sv_alpha_field_ofs = -1;
	sv.num_edicts = max_edicts = first + (int) (sizeof counts / sizeof counts[0]);
	for (j = first; j < sv.num_edicts; j++)
	{
		edict_t *ent = edict_at (j);
		memset (ent, 0, pr_edict_size);
		ent->v.modelindex = 301; /* outside the generated packed model range */
		ent->v.model = 3;
		ent->num_leafs = counts[j - first];
		if (ent->num_leafs == 2)
			ent->leafnums[1] = 9;
	}
	run_side (SIDE_C);
	run_side (SIDE_RUST);
	if (fatal_hit[SIDE_C] || !same_side (SIDE_C, SIDE_RUST) || pack->num_entities != 2
	    || pack->entities[0].number != first + 1 || pack->entities[1].number != first + 3)
		mismatch (i, "directed entity visibility");
}

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_fin = 0, fin = 0, fm_bytes = 0, fm_inf = 0, inf = 0, fm_nan = 0, nan_cases = 0;
	int	j;

	if (SvEntsHw_TargetFacts.client_size != sizeof (client_t)
	 || SvEntsHw_TargetFacts.client_lastcmd != offsetof (client_t, lastcmd)
	 || SvEntsHw_TargetFacts.client_incoming_sequence != offsetof (client_t, netchan.incoming_sequence)
	 || SvEntsHw_TargetFacts.v_wpn_sound != offsetof (entvars_t, wpn_sound)
	 || SvEntsHw_TargetFacts.max_packet_entities != MAX_PACKET_ENTITIES || MAX_PACKET_ENTITIES != 64
	 || SvEntsHw_TargetFacts.pf_sound != PF_SOUND
	 || MAX_PLAYER_CLASS != 6
	 || sizeof (usercmd_t) != 28)
	{
		printf ("sv_ents_hw differential harness (g4): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: client_t, entvars_t, usercmd_t and the facts table agree\n");

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x6a09e667f3bcc908ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		nonfinite = has_nan = 0;
		allow_nonfinite = chance (20) ? 1 + chance (40) : 0;
		fatpvs_fill = (byte) rnd ();

		gen_case ();
		snapshot ();
		run_side (SIDE_C);
		run_side (SIDE_F);
		run_side (SIDE_RUST);

		if (!same_side (SIDE_C, SIDE_RUST))
		{
			char	what[160];

			if (fatal_hit[SIDE_C] != fatal_hit[SIDE_RUST])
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
				snprintf (what, sizeof (what), "message byte %d (from %d): C %d, Rust %d", at,
					msgproto.cursize, msgdata[SIDE_C][at], msgdata[SIDE_RUST][at]);
			}
			else if (memcmp (&frames_out[SIDE_C], &frames_out[SIDE_RUST], sizeof (client_frame_t)))
			{
				int at = 0;
				while (((byte *) &frames_out[SIDE_C])[at] == ((byte *) &frames_out[SIDE_RUST])[at])
					at++;
				snprintf (what, sizeof (what), "the frame built, byte %d", at);
			}
			else
				snprintf (what, sizeof (what), "the call log");
			mismatch (i, what);
		}
		else if (!untouched ())
			mismatch (i, "a client or an edict the calls must not write");
		else
			tally (i);

		fin += !nonfinite;
		inf += nonfinite && !has_nan;
		nan_cases += has_nan;
		if (!same_side (SIDE_C, SIDE_F))
		{
			fm++;
			fm_fin += !nonfinite;
			fm_inf += nonfinite && !has_nan;
			fm_nan += has_nan;
			for (j = 0; j < msgproto.maxsize; j++)
				fm_bytes += msgdata[SIDE_C][j] != msgdata[SIDE_F][j];
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	directed_visibility (i);
	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases (%ld bytes); counted, not enforced\n",
		fm, i, fm_bytes);
	printf ("engine flags: of those, with every generated input finite: %ld of %ld cases\n", fm_fin, fin);
	printf ("engine flags: with an infinity and no NaN: %ld of %ld cases; with a NaN: %ld of %ld cases\n",
		fm_inf, inf, fm_nan, nan_cases);

	if (mismatches)
	{
		printf ("sv_ents_hw differential harness (g4): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_ents_hw differential harness (g4): PASS (%ld cases, byte for byte: the message, cursize, overflowed, the frame built, every Mod_LeafPVS, EDICT_NUM, PR_GetString, SV_ModelIndex, console and fatal call, and the clients and edicts untouched)\n", i);
	return 0;
}
