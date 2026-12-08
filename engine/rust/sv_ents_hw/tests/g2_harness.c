/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * g2_harness.c -- engine/rust/src/sv_ents_hw.rs against the C original of
 * HexenWorld's packet entity delta encoding (sv_ents.c, #469 slice G2), in
 * one binary.
 *
 * run_g2_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/world_target.c and
 * engine/rust/sv_ents_hw_target.c compiled in, and links the C original
 * twice: c_*, built as plain IEEE C, which the Rust must match byte for byte,
 * and f_*, built with the engine's -O2 -ffast-math, whose differences from
 * c_* are counted and printed but not enforced (see sv_ents_hw.rs).
 *
 * Each case does both halves of the slice from one seed:
 *
 * SV_ResolveAlphaField.  A field table of up to 14 defs named from a pool
 * with "alpha" in it zero, one or two times and its near misses ("alph",
 * "alphas", "Alpha", "") around it; ED_FieldDefAt sometimes answers NULL, and
 * ED_NumFieldDefs sometimes claims more defs than there are (the engine's
 * ED_FieldDefAt answers NULL past the end).  sv_alpha_field_ofs starts at the
 * same random value on each side.  Compared: its final value and the log of
 * ED_NumFieldDefs, ED_FieldDefAt and PR_GetString calls.
 *
 * SV_EmitPacketEntities.  A client with a random protocol (the U_ALPHA gate
 * is at 100), player class (in range and out of it either side), and delta
 * sequence (-1, or any int, whose low six bits pick the frame); a previous
 * frame and a new one of up to 64 entities each, numbered so they share many
 * entities and differ in some, usually ascending as the engine builds them
 * and sometimes not, with numbers 0 ("Unset entity number"), 512 to 599
 * ("Entity number >= 512") and 600 up (EDICT_NUM's bad number) mixed in.
 * Field by field, the new state equals the old or differs from it at the
 * edges that decide a bit: origins 0.1 apart in float either side (the test
 * is in double), angles of -0.0 against 0.0 and NaN, model indices either
 * side of 255.  Edicts are FL_CLASS_DEPENDENT a fifth of the time, with
 * model names 5 to 63 characters long whose class-digit variants are
 * precached or, now and then, not (SV_ModelIndex's SV_Error).  In a few
 * cases EDICT_NUM also takes negative numbers, which the engine's never does,
 * so the U_REMOVE Sys_Error is reached and compared.  The message is a
 * sizebuf of random size, fill and allowoverflow.  Compared: whether a fatal
 * call ended it and its text, cursize, the overflowed flag, every byte of the
 * buffer up to maxsize, and every EDICT_NUM, SV_ModelIndex (with the name
 * asked for) and console call in order.
 *
 * After the random cases come the directed ones, on the Rust alone: the
 * class-dependent model names the C overflows with (64 and 100 characters)
 * and the ones it writes before its buffer for (4 characters and empty),
 * where the port's defined behaviour is checked (sv_ents_hw.rs's header).
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice */
#define DECLARE_SIDE(P) \
	void	P##SV_ResolveAlphaField (void); \
	void	P##SV_EmitPacketEntities (client_t *client, packet_entities_t *to, sizebuf_t *msg); \
	extern int	P##sv_alpha_field_ofs;
DECLARE_SIDE(c_)
DECLARE_SIDE(f_)

/* the mirrored layouts */
size_t SvEntsHw_EntityState_sizeof (void);
size_t SvEntsHw_EntityState_offsetof_origin (void);
size_t SvEntsHw_EntityState_offsetof_modelindex (void);
size_t SvEntsHw_EntityState_offsetof_wpn_sound (void);
size_t SvEntsHw_EntityState_offsetof_alpha (void);
size_t SvEntsHw_PacketEntities_sizeof (void);
size_t SvEntsHw_PacketEntities_offsetof_entities (void);

/* the engine's storage, and what slice G1's half of the module reads */
server_t	sv;
sv_globals_t	sv_globals;
sizebuf_t	net_message;
int		sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;
/* what sv_ents_hw_target.c's slice G4 accessors read; unused here */
server_static_t	svs;
cvar_t		dmMode;
int		pr_edict_size;

#define NEDICT		600	/* EDICT_NUM's bound: 512..599 pass it and fail SV_WriteDelta's */
#define MSGMAX		4096
#define LOGMAX		16384
#define NNAME		8
#define NAMEMAX		128
#define NREG		(NNAME * MAX_PLAYER_CLASS)
#define NDEF		14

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
/* per case: whether the generators may hand out NaN and infinities (a fifth
 * of the cases, so the finite ones are counted apart in number) */
static int	allow_nonfinite;

static float odd_float (void)
{
	static const float odd[] = { 0.0f, -0.0f, 1e10f, -1e10f, 3e9f, -3e9f, 4095.9f, -4096.1f };
	switch (allow_nonfinite ? irand (4) : 2)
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
byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)	{ (void) leaf; (void) model; abort (); }

/* the edicts: only the members the slice reads are generated, per case, for
 * the numbers the frames name */
static edict_t	edicts[NEDICT];
static int	lenient;	/* EDICT_NUM takes negative numbers too */

static edict_t *edict_for (int n)
{
	return &edicts[n < 0 ? (int) ((-(long) n) % NEDICT) : n];
}

edict_t *EDICT_NUM (int n)
{
	logf_ ("EDICT %d\n", n);
	if ((n < 0 && !lenient) || n >= NEDICT)
		SV_Error ("EDICT_NUM: bad number %i", n);
	return edict_for (n);
}

/* the strings: 0 is "", then the model names, then the field names */
static char	strs[NNAME + 16][NAMEMAX];
static int	nstr;

const char *PR_GetString (int num)
{
	logf_ ("STR %d\n", num);
	if (num < 0 || num >= nstr)
	{
		fprintf (stderr, "harness bug: PR_GetString %d\n", num);
		abort ();
	}
	return strs[num];
}

/* the model precache: each model name with each class digit, as the
 * rewrite produces them */
static char	reg_name[NREG][NAMEMAX];
static int	reg_index[NREG];
static int	nreg;

int SV_ModelIndex (const char *name)
{
	int	i;

	logf_ ("MODEL \"%s\"\n", name);
	if (!name || !name[0])
		return 0;
	for (i = 0; i < nreg; i++)
		if (!strcmp (reg_name[i], name))
			return reg_index[i];
	SV_Error ("%s: model %s not precached", "SV_ModelIndex", name);
}

/* the field table */
static ddef_t	defs[NDEF];
static int	ndefs, ndefs_claimed;
static int	def_null[NDEF];	/* drawn per case, so every side sees the same */

int ED_NumFieldDefs (void)
{
	logf_ ("NUMDEFS\n");
	return ndefs_claimed;
}

ddef_t *ED_FieldDefAt (int i)
{
	if (i < 0 || i >= ndefs || def_null[i])
	{
		logf_ ("DEF %d NULL\n", i);
		return NULL;
	}
	logf_ ("DEF %d\n", i);
	return &defs[i];
}

/* --- the alpha field ----------------------------------------------------------- */

static int	field_str0;	/* index of the first field name in strs */

static void gen_fields (void)
{
	static const char *names[] = { "alpha", "alph", "alphas", "Alpha", "", "origin", "alpha ", "scale" };
	int	i, k, nalpha = irand (3);

	field_str0 = nstr;
	for (k = 0; k < (int) (sizeof (names) / sizeof (names[0])); k++)
		strcpy (strs[nstr++], names[k]);
	ndefs = irand (NDEF + 1);
	for (i = 0; i < ndefs; i++)
	{
		defs[i].pad = (unsigned short) rnd ();
		defs[i].type = (unsigned short) rnd ();
		defs[i].ofs = chance (70) ? irand (600) : (int) rnd ();
		defs[i].s_name = field_str0 + 1 + irand ((int) (sizeof (names) / sizeof (names[0])) - 1);
	}
	for (k = 0; k < nalpha && ndefs; k++)
		defs[irand (ndefs)].s_name = field_str0;
	ndefs_claimed = chance (10) ? ndefs + irand (3) : chance (5) ? -irand (3) : ndefs;
	k = chance (20) ? 30 : 0;
	for (i = 0; i < NDEF; i++)
		def_null[i] = chance (k);
}

/* --- the model names ------------------------------------------------------------ */

static int	name_str0;

static void gen_names (void)
{
	static const int lens[] = { 5, 6, 9, 14, 20, 63, 62 };
	int	i, d, len, k;

	nstr = 1;
	strs[0][0] = 0;
	name_str0 = nstr;
	nreg = 0;
	for (i = 0; i < NNAME; i++)
	{
		char	*s = strs[nstr++];

		len = chance (60) ? lens[irand (7)] : 5 + irand (59);
		for (k = 0; k < len; k++)
			s[k] = "models/abcdefgxyz_.123456"[irand (25)];
		s[len] = 0;
		for (d = 1; d <= MAX_PLAYER_CLASS; d++)
		{
			if (chance (3))
				continue;	/* not precached */
			strcpy (reg_name[nreg], s);
			reg_name[nreg][len - 5] = (char) ('0' + d);
			switch (irand (4))
			{
			case 0: reg_index[nreg] = 256 + irand (800); break;
			case 1: reg_index[nreg] = 255 - irand (2); break;
			default: reg_index[nreg] = irand (256); break;
			}
			nreg++;
		}
	}
}

/* --- the frames -------------------------------------------------------------------- */

static client_t		client;
static packet_entities_t	topack;
static packet_entities_t	*to;
static packet_entities_t	*fromp;

/* per case: whether numbers that end the frame in a fatal call are drawn
 * (a third of the cases, so most frames are written to the end) */
static int	bad_numbers;

static int gen_number (void)
{
	switch (bad_numbers ? irand (60) : 4)
	{
	case 0: return 0;
	case 1: return 512 + irand (88);
	/* up to 9999, the merge's end marker, and no further: a new entity
	 * numbered past it never ends the C's loop (it is an edict index, under
	 * 768, in the engine) */
	case 2: return chance (20) ? 9999 : 600 + irand (9400);
	case 3: return lenient ? -1 - irand (2000) : 1 + irand (511);
	default: return 1 + irand (chance (50) ? 80 : 511);
	}
}

static int cmp_int (const void *a, const void *b)
{
	int x = *(const int *) a, y = *(const int *) b;
	return x < y ? -1 : x > y;
}

static void gen_numbers (int *out, int n, const int *share, int nshare)
{
	int	i;

	for (i = 0; i < n; i++)
		out[i] = nshare && chance (70) ? share[irand (nshare)] : gen_number ();
	if (!chance (5))
		qsort (out, (size_t) n, sizeof (int), cmp_int);
}

static float gen_origin (float base)
{
	switch (irand (12))
	{
	case 0: return base + jitter (0.1f);
	case 1: return base - jitter (0.1f);
	case 2: return base + jitter (0.1f) * 2;
	case 3: return frand (-5000, 5000);
	case 4: return odd_float ();
	case 5: return base + frand (-1, 1);
	default: return base;
	}
}

static float gen_angle (float base)
{
	switch (irand (10))
	{
	case 0: return frand (-720, 720);
	case 1: return odd_float ();
	case 2: return base == 0 ? -base : base;
	case 3: return jitter (base);
	default: return base;
	}
}

static int gen_small (int base)
{
	static const int pool[] = { 0, 1, 2, 7, 255, 256, -1, 100, 65535, 65536 };
	switch (irand (8))
	{
	case 0: return pool[irand (10)];
	case 1: return (int) rnd ();
	default: return base;
	}
}

static void gen_state (entity_state_t *s, int number, const entity_state_t *base)
{
	int	k;

	memset (s, 0, sizeof (*s));
	s->number = number;
	s->flags = (int) rnd ();
	for (k = 0; k < 3; k++)
	{
		s->origin[k] = gen_origin (base->origin[k]);
		s->angles[k] = gen_angle (base->angles[k]);
	}
	s->modelindex = gen_small (base->modelindex);
	s->frame = gen_small (base->frame);
	s->colormap = gen_small (base->colormap);
	s->skinnum = gen_small (base->skinnum);
	s->effects = gen_small (base->effects);
	s->scale = gen_small (base->scale);
	s->drawflags = gen_small (base->drawflags);
	s->abslight = gen_small (base->abslight);
	s->wpn_sound = chance (70) ? 0 : gen_small (base->wpn_sound);
	s->alpha = chance (60) ? base->alpha : (byte) rnd ();
}

static void gen_base (entity_state_t *s, int number)
{
	static const entity_state_t	zero;
	int	k;

	gen_state (s, number, &zero);
	if (chance (50))
		for (k = 0; k < 3; k++)
			s->origin[k] = frand (-4000, 4000);
}

static void gen_edict (int n)
{
	edict_t	*e = edict_for (n);

	gen_base (&e->baseline, n);
	e->v.flags = chance (20) ? (float) (FL_CLASS_DEPENDENT | (rnd () & 0xff)) : (float) (rnd () & 0xffff);
	if (chance (2))
		e->v.flags = odd_float ();
	e->v.model = chance (85) ? name_str0 + irand (NNAME) : 0;
}

static void gen_frames (void)
{
	static const int	protos[] = { 24, 25, 26, 99, 100, 101 };
	int	fromnums[MAX_PACKET_ENTITIES], tonums[MAX_PACKET_ENTITIES];
	int	nfrom, nto, i, j;
	packet_entities_t	*f;

	bad_numbers = chance (33);
	lenient = bad_numbers && chance (10);
	client.protocol = chance (90) ? protos[irand (6)] : (int) rnd ();
	client.playerclass = irand (MAX_PLAYER_CLASS + 4) - 2;
	switch (irand (10))
	{
	case 0: case 1: case 2: client.delta_sequence = -1; break;
	case 3: client.delta_sequence = (int) rnd (); break;
	default: client.delta_sequence = irand (1000); break;
	}
	f = &client.frames[client.delta_sequence & UPDATE_MASK].entities;
	fromp = client.delta_sequence != -1 ? f : NULL;

	nfrom = chance (10) ? 0 : chance (10) ? MAX_PACKET_ENTITIES : irand (MAX_PACKET_ENTITIES + 1);
	gen_numbers (fromnums, nfrom, NULL, 0);
	nto = chance (10) ? 0 : chance (10) ? MAX_PACKET_ENTITIES : irand (MAX_PACKET_ENTITIES + 1);
	gen_numbers (tonums, nto, fromnums, nfrom);

	for (i = 0; i < nto; i++)
		if (tonums[i] < NEDICT)
			gen_edict (tonums[i]);

	f->num_entities = nfrom;
	for (i = 0; i < nfrom; i++)
		gen_base (&f->entities[i], fromnums[i]);
	/* sometimes the new frame is the old one, as when the client acked the
	 * frame being rebuilt */
	to = fromp && chance (3) ? fromp : &topack;
	if (to == fromp)
		for (i = 0; i < nfrom; i++)
			if (fromnums[i] < NEDICT)
				gen_edict (fromnums[i]);
	if (to == &topack)
	{
		topack.num_entities = nto;
		for (i = 0; i < nto; i++)
		{
			const entity_state_t	*base = NULL;

			for (j = 0; fromp && j < nfrom; j++)
				if (f->entities[j].number == tonums[i])
					base = &f->entities[j];
			if (!base && tonums[i] < NEDICT)
				base = &edict_for (tonums[i])->baseline;
			if (base)
				gen_state (&topack.entities[i], tonums[i], base);
			else
				gen_base (&topack.entities[i], tonums[i]);
		}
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

static int	alpha_init;

static int *alpha_ofs (int s)
{
	return s == SIDE_C ? &c_sv_alpha_field_ofs : s == SIDE_F ? &f_sv_alpha_field_ofs : &sv_alpha_field_ofs;
}

static void resolve_side (int s)
{
	begin (s);
	*alpha_ofs (s) = alpha_init;
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
	{
		if (s == SIDE_C)
			c_SV_ResolveAlphaField ();
		else if (s == SIDE_F)
			f_SV_ResolveAlphaField ();
		else
			SV_ResolveAlphaField ();
	}
	fatal_armed = 0;
}

static sizebuf_t	msgs[3];
static byte		msgdata[3][MSGMAX];
static byte		msginit[MSGMAX];
static sizebuf_t	msgproto;

static void emit_side (int s)
{
	if (getenv ("HARNESS_TRACE"))
		fprintf (stderr, "emit side %d: delta %d, from %d, to %d\n", s, client.delta_sequence,
			fromp ? fromp->num_entities : -1, to->num_entities);
	begin (s);
	msgs[s] = msgproto;
	msgs[s].data = msgdata[s];
	memcpy (msgdata[s], msginit, MSGMAX);
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
	{
		if (s == SIDE_C)
			c_SV_EmitPacketEntities (&client, to, &msgs[s]);
		else if (s == SIDE_F)
			f_SV_EmitPacketEntities (&client, to, &msgs[s]);
		else
			SV_EmitPacketEntities (&client, to, &msgs[s]);
	}
	fatal_armed = 0;
}

static void gen_msg (void)
{
	int	i;

	memset (&msgproto, 0, sizeof (msgproto));
	msgproto.name = "harness";
	msgproto.maxsize = chance (75) ? 1500 + irand (MSGMAX - 1500 + 1) : irand (400);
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
		printf ("    C    \"%.600s\"\n    Rust \"%.600s\"\n", logs[SIDE_C], logs[SIDE_RUST]);
	}
}

static int same_log (int a, int b)
{
	return fatal_hit[a] == fatal_hit[b]
		&& loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

static int same_resolve (int a, int b)
{
	return *alpha_ofs (a) == *alpha_ofs (b) && same_log (a, b);
}

static int same_emit (int a, int b)
{
	return same_log (a, b)
		&& msgs[a].cursize == msgs[b].cursize
		&& msgs[a].overflowed == msgs[b].overflowed
		&& !memcmp (msgdata[a], msgdata[b], (size_t) msgproto.maxsize);
}

/* --- outcomes ----------------------------------------------------------------- */

enum {
	O_RESOLVE, O_FOUND, O_NONE, O_NULLDEF,
	O_EMIT, O_NODELTA, O_DELTA, O_UPDATE, O_NEW, O_REMOVE, O_SAME_FRAME,
	O_ORIGIN, O_ANGLE, O_COLORMAP, O_SKIN, O_DRAWFLAGS, O_FRAME, O_EFFECTS,
	O_MODEL8, O_MODEL16, O_SCALE, O_ABSLIGHT, O_ALPHA, O_SOUND, O_MOREBITS2,
	O_ALPHA_GATED, O_CLASSDEP, O_CLASS_OOR,
	O_UNSET, O_GE512, O_UREMOVE, O_BADEDICT, O_NOTPRECACHED, O_SZFATAL, O_OVERFLOWED,
	O_NUM
};
static const char *outcome_names[O_NUM] = {
	"resolve", "found", "none", "null_def",
	"emit", "nodelta", "delta", "update", "new", "remove", "same_frame",
	"origin", "angle", "colormap", "skin", "drawflags", "frame", "effects",
	"model8", "model16", "scale", "abslight", "alpha", "sound", "morebits2",
	"alpha_gated", "class_dep", "class_oor",
	"unset", "ge512", "u_remove", "bad_edict", "not_precached", "sz_fatal", "overflowed"
};
static long	outcomes[O_NUM];

static void tally_resolve (void)
{
	outcomes[O_RESOLVE]++;
	if (c_sv_alpha_field_ofs != -1)
		outcomes[O_FOUND]++;
	else
		outcomes[O_NONE]++;
	if (strstr (logs[SIDE_C], " NULL\n"))
		outcomes[O_NULLDEF]++;
}

/* walk the C side's message as a client would, counting what each update
 * carried; a walk that does not end on cursize is a harness bug */
static int walk (long i)
{
	const byte	*p = msgdata[SIDE_C];
	int		at = msgproto.cursize, end = msgs[SIDE_C].cursize;
	int		cmd, bits, n = 0;

#define NEED(k)	do { if (at + (k) > end) goto bad; } while (0)
#define RB()	(p[at++])
#define RS()	(at += 2, p[at - 2] | (p[at - 1] << 8))
	NEED (1);
	cmd = RB ();
	if (cmd == svc_deltapacketentities)
	{
		NEED (1);
		at++;
	}
	else if (cmd != svc_packetentities)
		goto bad;
	for (;;)
	{
		NEED (2);
		bits = RS ();
		if (!bits)
			break;
		if (bits & U_REMOVE)
		{
			outcomes[O_REMOVE]++;
			continue;
		}
		bits &= ~511;
		if (bits & U_MOREBITS)
		{
			NEED (1);
			bits |= RB ();
		}
		if (bits & U_MOREBITS2)
		{
			NEED (1);
			bits |= RB () << 16;
			outcomes[O_MOREBITS2]++;
		}
		if (bits & U_MODEL)
		{
			NEED ((bits & U_MODEL16) ? 2 : 1);
			at += (bits & U_MODEL16) ? 2 : 1;
			outcomes[(bits & U_MODEL16) ? O_MODEL16 : O_MODEL8]++;
		}
#define F(bit, size, o)	if (bits & (bit)) { NEED (size); at += (size); outcomes[o]++; }
		F (U_FRAME, 1, O_FRAME)
		F (U_COLORMAP, 1, O_COLORMAP)
		F (U_SKIN, 1, O_SKIN)
		F (U_DRAWFLAGS, 1, O_DRAWFLAGS)
		F (U_EFFECTS, 4, O_EFFECTS)
		F (U_ORIGIN1, 2, O_ORIGIN)
		F (U_ANGLE1, 1, O_ANGLE)
		F (U_ORIGIN2, 2, O_ORIGIN)
		F (U_ANGLE2, 1, O_ANGLE)
		F (U_ORIGIN3, 2, O_ORIGIN)
		F (U_ANGLE3, 1, O_ANGLE)
		F (U_SCALE, 1, O_SCALE)
		F (U_ABSLIGHT, 1, O_ABSLIGHT)
		F (U_ALPHA, 1, O_ALPHA)
		F (U_SOUND, 2, O_SOUND)
#undef F
		n++;
	}
	if (at != end)
		goto bad;
	return n;
bad:
	printf ("harness bug: case #%ld: the C message does not walk (at %d of %d)\n", i, at, end);
	mismatches++;
	return -1;
#undef NEED
#undef RB
#undef RS
}

static void tally_emit (long i)
{
	const char	*p = logs[SIDE_C];
	int		k, j, newcount = 0;

	outcomes[O_EMIT]++;
	outcomes[fromp ? O_DELTA : O_NODELTA]++;
	if (to == fromp)
		outcomes[O_SAME_FRAME]++;
	if (strstr (p, "MODEL "))
	{
		outcomes[O_CLASSDEP]++;
		if (client.playerclass <= 0 || client.playerclass > MAX_PLAYER_CLASS)
			outcomes[O_CLASS_OOR]++;
	}
	if (strstr (p, "Unset entity number"))
		outcomes[O_UNSET]++;
	if (strstr (p, "Entity number >= 512"))
		outcomes[O_GE512]++;
	if (strstr (p, "U_REMOVE"))
		outcomes[O_UREMOVE]++;
	if (strstr (p, "bad number"))
		outcomes[O_BADEDICT]++;
	if (strstr (p, "not precached"))
		outcomes[O_NOTPRECACHED]++;
	if (strstr (p, "SZ_GetSpace") && fatal_hit[SIDE_C])
		outcomes[O_SZFATAL]++;
	if (client.protocol < PROTOCOL_VERSION_HEXENWAIL_1)
		for (k = 0; k < to->num_entities; k++)
			for (j = 0; fromp && j < fromp->num_entities; j++)
				if (fromp->entities[j].number == to->entities[k].number
				 && fromp->entities[j].alpha != to->entities[k].alpha)
				{
					outcomes[O_ALPHA_GATED]++;
					k = to->num_entities;
					break;
				}
	if (msgs[SIDE_C].overflowed && !msgproto.overflowed)
		outcomes[O_OVERFLOWED]++;
	if (fatal_hit[SIDE_C] || msgs[SIDE_C].overflowed)
		return;
	if (walk (i) < 0)
		return;
	/* which branches the merge took, from the numbers alone (counting only;
	 * the C is the oracle) */
	{
		int	ni = 0, oi = 0, oldmax = fromp ? fromp->num_entities : 0;
		int	upd = 0;

		while (ni < to->num_entities || oi < oldmax)
		{
			int nn = ni >= to->num_entities ? 9999 : to->entities[ni].number;
			int on = oi >= oldmax ? 9999 : fromp->entities[oi].number;
			if (nn == on) { upd = 1; ni++; oi++; }
			else if (nn < on) { newcount = 1; ni++; }
			else oi++;
		}
		outcomes[O_UPDATE] += upd;
		outcomes[O_NEW] += newcount;
	}
}

/* --- layouts ------------------------------------------------------------------- */

static int check_layouts (void)
{
	int	bad = 0;

#define CK(a, b) if ((size_t) (a) != (size_t) (b)) { printf ("layout: %s is %zu, the Rust has %zu\n", #a, (size_t) (a), (size_t) (b)); bad = 1; }
	CK (sizeof (entity_state_t), SvEntsHw_EntityState_sizeof ());
	CK (offsetof (entity_state_t, origin), SvEntsHw_EntityState_offsetof_origin ());
	CK (offsetof (entity_state_t, modelindex), SvEntsHw_EntityState_offsetof_modelindex ());
	CK (offsetof (entity_state_t, wpn_sound), SvEntsHw_EntityState_offsetof_wpn_sound ());
	CK (offsetof (entity_state_t, alpha), SvEntsHw_EntityState_offsetof_alpha ());
	CK (sizeof (packet_entities_t), SvEntsHw_PacketEntities_sizeof ());
	CK (offsetof (packet_entities_t, entities), SvEntsHw_PacketEntities_offsetof_entities ());
	CK (SvEntsHw_TargetFacts.client_frame_size, sizeof (client_frame_t));
	CK (SvEntsHw_TargetFacts.u_alpha, U_ALPHA);
#undef CK
	return bad;
}

/* --- the directed cases ------------------------------------------------------- */

/* a class-dependent model name the C overflows NewName with, or writes
 * before it for: the Rust alone, against the port's documented behaviour */
static void directed_name (int len)
{
	char	want[256], name[NAMEMAX];
	int	k, cap = MAX_QPATH - 1, n;

	rng = 0x51ed2701f3a5b7c9ull + (uint64_t) len;
	nstr = 1;
	strs[0][0] = 0;
	for (k = 0; k < len && k < NAMEMAX - 1; k++)
		name[k] = (char) ('a' + k % 26);
	name[k] = 0;
	strcpy (strs[nstr], name);
	name_str0 = nstr++;
	nreg = 0;
	lenient = 0;
	client.protocol = 100;
	client.playerclass = 3;
	client.delta_sequence = -1;
	fromp = NULL;
	to = &topack;
	topack.num_entities = 1;
	memset (&edicts[1], 0, sizeof (edicts[1]));
	edicts[1].v.flags = FL_CLASS_DEPENDENT;
	edicts[1].v.model = name_str0;
	memset (&topack.entities[0], 0, sizeof (topack.entities[0]));
	topack.entities[0].number = 1;
	memset (&msgproto, 0, sizeof (msgproto));
	msgproto.maxsize = MSGMAX;
	emit_side (SIDE_RUST);

	n = len < cap ? len : cap;
	memcpy (name, strs[name_str0], (size_t) n);
	name[n] = 0;
	if (n >= 5)
		name[n - 5] = '3';
	snprintf (want, sizeof (want), "EDICT 1\nSTR %d\nMODEL \"%s\"\n", name_str0, name);
	if (n)	/* the stub SV_Errors for a name it does not have, as the engine's does */
		snprintf (want + strlen (want), sizeof (want) - strlen (want),
			"SV_Error: SV_ModelIndex: model %s not precached\n", name);
	if (strcmp (logs[SIDE_RUST], want) || fatal_hit[SIDE_RUST] != (n != 0))
	{
		mismatches++;
		printf ("MISMATCH directed name of %d: want \"%s\", Rust \"%s\"\n", len, want, logs[SIDE_RUST]);
	}
}

/* --- main --------------------------------------------------------------------- */

/* HARNESS_TRACE: on a crash, the crashing side's call log so far */
static void on_segv (int sig)
{
	(void) sig;
	fprintf (stderr, "SIGSEGV on side %d after:\n%s\n", side, logs[side]);
	_exit (139);
}

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm_res = 0, fm_emit = 0, fm_fin_emit = 0, fin_emit = 0, fm_bytes = 0;
	int	j;

	if (check_layouts ())
	{
		printf ("sv_ents_hw differential harness (g2): FAIL, the mirrored layouts differ\n");
		return 1;
	}
	printf ("layouts: entity_state_t, packet_entities_t and the facts table agree\n");

	if (getenv ("HARNESS_TRACE"))
		signal (SIGSEGV, on_segv);
	/* HARNESS_FROM replays from one case, for debugging */
	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		if (getenv ("HARNESS_TRACE"))
			fprintf (stderr, "case %ld\n", i);
		rng = 0x6a09e667f3bcc909ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		nonfinite = 0;
		allow_nonfinite = chance (20);

		/* SV_ResolveAlphaField */
		gen_names ();
		gen_fields ();
		alpha_init = chance (50) ? -1 : (int) rnd ();
		resolve_side (SIDE_C);
		resolve_side (SIDE_F);
		resolve_side (SIDE_RUST);
		if (fatal_hit[SIDE_C])
			mismatch (i, "harness bug: SV_ResolveAlphaField ended in a fatal call");
		else if (!same_resolve (SIDE_C, SIDE_RUST))
			mismatch (i, "SV_ResolveAlphaField (sv_alpha_field_ofs or its calls)");
		else
			tally_resolve ();
		fm_res += !same_resolve (SIDE_C, SIDE_F);

		/* SV_EmitPacketEntities */
		gen_frames ();
		gen_msg ();
		emit_side (SIDE_C);
		emit_side (SIDE_F);
		emit_side (SIDE_RUST);
		if (!same_emit (SIDE_C, SIDE_RUST))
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
				snprintf (what, sizeof (what), "message byte %d: C %d, Rust %d", at,
					msgdata[SIDE_C][at], msgdata[SIDE_RUST][at]);
			}
			else
				snprintf (what, sizeof (what), "the call log");
			mismatch (i, what);
		}
		else
			tally_emit (i);
		fin_emit += !nonfinite;
		if (!same_emit (SIDE_C, SIDE_F))
		{
			fm_emit++;
			fm_fin_emit += !nonfinite;
			for (j = 0; j < msgproto.maxsize; j++)
				fm_bytes += msgdata[SIDE_C][j] != msgdata[SIDE_F][j];
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	directed_name (64);
	directed_name (100);
	directed_name (4);
	directed_name (0);

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld SV_ResolveAlphaField and %ld of %ld packet-entity cases (%ld bytes); counted, not enforced\n",
		fm_res, i, fm_emit, i, fm_bytes);
	printf ("engine flags: of those, with every input finite: %ld of %ld packet-entity cases\n",
		fm_fin_emit, fin_emit);

	if (mismatches)
	{
		printf ("sv_ents_hw differential harness (g2): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_ents_hw differential harness (g2): PASS (%ld cases and 4 directed, byte for byte: sv_alpha_field_ofs and the field table calls, the message, cursize, overflowed, every EDICT_NUM and SV_ModelIndex call, console and fatal calls)\n", i);
	return 0;
}
