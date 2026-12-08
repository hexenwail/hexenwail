/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * g3_harness.c -- engine/rust/src/sv_ents_hw.rs against the C original of
 * HexenWorld's inventory update (sv_ents.c's SV_WriteInventory, #469 slice
 * G3), in one binary.
 *
 * run_g3_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/world_target.c and
 * engine/rust/sv_ents_hw_target.c compiled in, and links the C original
 * twice: c_*, built as plain IEEE C, which the Rust must match byte for byte,
 * and f_*, built with the engine's -O2 -ffast-math, whose differences from
 * c_* are counted and printed but not enforced (see sv_ents_hw.rs).
 *
 * Each case, from one seed: a client_t whose send_all_v is clear, 1, or any
 * int, and whose old_v is entvars_t-sized random bytes; an edict whose v is
 * the same random bytes in a fifth of the cases and others elsewhere.  Then
 * every field SV_WriteInventory diffs is drawn as a pair, old and new: the
 * float fields equal (bit for bit), apart by one ulp, -0.0 against 0.0, or
 * any of a pool that crosses each width the C converts them to (the byte,
 * short and long writes, the int range, past it), NaN and the infinities in
 * a fifth of the cases (two in five of those the infinities alone, so the
 * -ffast-math count can tell them apart); cameramode as an int, its old
 * value any int or a small one; the eight string_t puzzle
 * pieces as indices into a string table of empty to 120-character strings.
 * In a fifth of the cases every pair is equal and finite, so only
 * teleport_time can make a message; in a quarter one to three fields are
 * drawn as above and every other pair is equal, with teleport_time in the
 * past, so the message often carries sc1 or sc2 alone.  teleport_time is
 * drawn about sv.time, a random double: the float nearest it, the next float
 * up and down, 0, and far either side.  The message is a sizebuf of random size, fill,
 * allowoverflow and overflowed, so SZ_GetSpace's overflow and its Sys_Error
 * are reached.  Compared: whether a fatal call ended it and its text,
 * cursize, the overflowed flag, every byte of the buffer up to maxsize,
 * every PR_GetString and console call in order, the client_t from 4096
 * bytes before old_v to its end (old_v and send_all_v and their neighbours),
 * and the whole edict, which the call must not touch.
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
void	c_SV_WriteInventory (client_t *host_cl, edict_t *ent, sizebuf_t *msg);
void	f_SV_WriteInventory (client_t *host_cl, edict_t *ent, sizebuf_t *msg);

/* the engine's storage, and what slices G1 and G2 of the module read */
server_t	sv;
sv_globals_t	sv_globals;
sizebuf_t	net_message;
int		sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;
/* what sv_ents_hw_target.c's slice G4 accessors read; unused here */
server_static_t	svs;
cvar_t		dmMode;
int		pr_edict_size;

#define MSGMAX		4096
#define LOGMAX		16384
#define NSTR		24
#define STRMAX		128
#define CL_WINDOW	4096	/* compared bytes of client_t before old_v */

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

/* set when a compared field holds a NaN or an infinity, and has_nan when one
 * holds a NaN: -ffast-math assumes neither, so the engine-flags count is
 * split on them */
static int	nonfinite, has_nan;
/* per case: whether the generators may hand out NaN and infinities */
static int	allow_nonfinite;	/* 2: infinities only */

static float bits_float (uint32_t u)
{
	float	f;
	memcpy (&f, &u, sizeof (f));
	return f;
}

static float gen_float (void)
{
	static const float pool[] = {
		0.0f, -0.0f, 1.0f, 2.0f, 7.0f, 15.0f, 100.0f, 127.5f, 128.0f, 254.5f,
		255.0f, 255.99f, 256.0f, 300.0f, -1.0f, -0.5f, 0.5f, -128.0f, -129.0f,
		32767.0f, 32768.0f, 65535.0f, 65536.0f, -32768.0f, -32769.0f, 1e6f,
		16777217.0f, 2147483520.0f, 2147483648.0f, -2147483648.0f,
		-2147483904.0f, 3e9f, -3e9f, 1e10f, -1e10f, 1e-40f, -1e-40f, 1e30f
	};

	if (allow_nonfinite && chance (15))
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
	switch (irand (4))
	{
	case 0: return frand (-1000, 1000);
	case 1: return (float) irand (300);
	default: return pool[irand ((int) (sizeof (pool) / sizeof (pool[0])))];
	}
}

/* a float a compared field holds, noted */
static void note (float f)
{
	nonfinite |= isnan (f) || isinf (f);
	has_nan |= isnan (f);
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

/* the rest of the module's callees, which this slice never reaches */
void *Hunk_AllocName (int size, const char *name)	{ (void) size; (void) name; abort (); }
byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)	{ (void) leaf; (void) model; abort (); }
edict_t *EDICT_NUM (int n)			{ (void) n; abort (); }
int SV_ModelIndex (const char *name)		{ (void) name; abort (); }
int ED_NumFieldDefs (void)			{ abort (); }
ddef_t *ED_FieldDefAt (int i)			{ (void) i; abort (); }

/* the strings: 0 is "", then random ones */
static char	strs[NSTR][STRMAX];

const char *PR_GetString (int num)
{
	logf_ ("STR %d\n", num);
	if (num < 0 || num >= NSTR)
	{
		fprintf (stderr, "harness bug: PR_GetString %d\n", num);
		abort ();
	}
	return strs[num];
}

static void gen_strings (void)
{
	static const int lens[] = { 0, 1, 5, 12, 31, 64, 120 };
	int	i, k, len;

	strs[0][0] = 0;
	for (i = 1; i < NSTR; i++)
	{
		len = chance (50) ? lens[irand (7)] : irand (40);
		for (k = 0; k < len; k++)
			strs[i][k] = "abcdefgh_ijklmnop/.0123456789 "[irand (30)];
		strs[i][len] = 0;
	}
}

/* --- the fields, in the C's order ----------------------------------------------- */

enum { K_FLOAT, K_INT, K_STRING, K_TELEPORT };
enum { W_NONE, W_BYTE, W_SHORT, W_LONG, W_FLOAT, W_STRING };

typedef struct
{
	const char	*name;
	size_t		ofs;
	int		kind, sc, bit, write;
} field_t;

#define FV(f)	#f, offsetof (entvars_t, f)
static const field_t fields[] = {
	{ FV(health), K_FLOAT, 1, SC1_HEALTH, W_SHORT },
	{ FV(level), K_FLOAT, 1, SC1_LEVEL, W_BYTE },
	{ FV(intelligence), K_FLOAT, 1, SC1_INTELLIGENCE, W_BYTE },
	{ FV(wisdom), K_FLOAT, 1, SC1_WISDOM, W_BYTE },
	{ FV(strength), K_FLOAT, 1, SC1_STRENGTH, W_BYTE },
	{ FV(dexterity), K_FLOAT, 1, SC1_DEXTERITY, W_BYTE },
	{ FV(teleport_time), K_TELEPORT, 1, SC1_TELEPORT_TIME, W_NONE },
	{ FV(bluemana), K_FLOAT, 1, SC1_BLUEMANA, W_BYTE },
	{ FV(greenmana), K_FLOAT, 1, SC1_GREENMANA, W_BYTE },
	{ FV(experience), K_FLOAT, 1, SC1_EXPERIENCE, W_LONG },
	{ FV(cnt_torch), K_FLOAT, 1, SC1_CNT_TORCH, W_BYTE },
	{ FV(cnt_h_boost), K_FLOAT, 1, SC1_CNT_H_BOOST, W_BYTE },
	{ FV(cnt_sh_boost), K_FLOAT, 1, SC1_CNT_SH_BOOST, W_BYTE },
	{ FV(cnt_mana_boost), K_FLOAT, 1, SC1_CNT_MANA_BOOST, W_BYTE },
	{ FV(cnt_teleport), K_FLOAT, 1, SC1_CNT_TELEPORT, W_BYTE },
	{ FV(cnt_tome), K_FLOAT, 1, SC1_CNT_TOME, W_BYTE },
	{ FV(cnt_summon), K_FLOAT, 1, SC1_CNT_SUMMON, W_BYTE },
	{ FV(cnt_invisibility), K_FLOAT, 1, SC1_CNT_INVISIBILITY, W_BYTE },
	{ FV(cnt_glyph), K_FLOAT, 1, SC1_CNT_GLYPH, W_BYTE },
	{ FV(cnt_haste), K_FLOAT, 1, SC1_CNT_HASTE, W_BYTE },
	{ FV(cnt_blast), K_FLOAT, 1, SC1_CNT_BLAST, W_BYTE },
	{ FV(cnt_polymorph), K_FLOAT, 1, SC1_CNT_POLYMORPH, W_BYTE },
	{ FV(cnt_flight), K_FLOAT, 1, SC1_CNT_FLIGHT, W_BYTE },
	{ FV(cnt_cubeofforce), K_FLOAT, 1, SC1_CNT_CUBEOFFORCE, W_BYTE },
	{ FV(cnt_invincibility), K_FLOAT, 1, SC1_CNT_INVINCIBILITY, W_BYTE },
	{ FV(artifact_active), K_FLOAT, 1, SC1_ARTIFACT_ACTIVE, W_BYTE },
	{ FV(artifact_low), K_FLOAT, 1, SC1_ARTIFACT_LOW, W_BYTE },
	{ FV(movetype), K_FLOAT, 1, SC1_MOVETYPE, W_BYTE },
	{ FV(cameramode), K_INT, 1, SC1_CAMERAMODE, W_BYTE },
	{ FV(hasted), K_FLOAT, 1, SC1_HASTED, W_FLOAT },
	{ FV(inventory), K_FLOAT, 1, SC1_INVENTORY, W_BYTE },
	{ FV(rings_active), K_FLOAT, 1, SC1_RINGS_ACTIVE, W_BYTE },
	{ FV(rings_low), K_FLOAT, 2, SC2_RINGS_LOW, W_BYTE },
	{ FV(armor_amulet), K_FLOAT, 2, SC2_AMULET, W_BYTE },
	{ FV(armor_bracer), K_FLOAT, 2, SC2_BRACER, W_BYTE },
	{ FV(armor_breastplate), K_FLOAT, 2, SC2_BREASTPLATE, W_BYTE },
	{ FV(armor_helmet), K_FLOAT, 2, SC2_HELMET, W_BYTE },
	{ FV(ring_flight), K_FLOAT, 2, SC2_FLIGHT_T, W_BYTE },
	{ FV(ring_water), K_FLOAT, 2, SC2_WATER_T, W_BYTE },
	{ FV(ring_turning), K_FLOAT, 2, SC2_TURNING_T, W_BYTE },
	{ FV(ring_regeneration), K_FLOAT, 2, SC2_REGEN_T, W_BYTE },
	{ FV(puzzle_inv1), K_STRING, 2, SC2_PUZZLE1, W_STRING },
	{ FV(puzzle_inv2), K_STRING, 2, SC2_PUZZLE2, W_STRING },
	{ FV(puzzle_inv3), K_STRING, 2, SC2_PUZZLE3, W_STRING },
	{ FV(puzzle_inv4), K_STRING, 2, SC2_PUZZLE4, W_STRING },
	{ FV(puzzle_inv5), K_STRING, 2, SC2_PUZZLE5, W_STRING },
	{ FV(puzzle_inv6), K_STRING, 2, SC2_PUZZLE6, W_STRING },
	{ FV(puzzle_inv7), K_STRING, 2, SC2_PUZZLE7, W_STRING },
	{ FV(puzzle_inv8), K_STRING, 2, SC2_PUZZLE8, W_STRING },
	{ FV(max_health), K_FLOAT, 2, SC2_MAXHEALTH, W_SHORT },
	{ FV(max_mana), K_FLOAT, 2, SC2_MAXMANA, W_BYTE },
	{ FV(flags), K_FLOAT, 2, SC2_FLAGS, W_FLOAT },
};
#undef FV
#define NFIELD	((int) (sizeof (fields) / sizeof (fields[0])))

/* --- the client and the edict ------------------------------------------------------ */

static client_t		clients[3], client_init;
static edict_t		edicts[3], edict_init;
static int		mode;	/* per case: 0 every field drawn, 1 quiet, 2 sparse */
static int		picked[64];	/* sparse: the fields drawn as usual */
static int		quiet;	/* per field: the pair equal and finite */
static int		calm;	/* per field: quiet, and teleport_time not ahead */

static void put_float (entvars_t *v, size_t ofs, float f)	{ memcpy ((byte *) v + ofs, &f, sizeof (f)); }
static void put_int (entvars_t *v, size_t ofs, int i)		{ memcpy ((byte *) v + ofs, &i, sizeof (i)); }

static void gen_pair (const field_t *fd, entvars_t *nv, entvars_t *ov)
{
	float	o, n;
	int	oi, ni;

	switch (fd->kind)
	{
	case K_TELEPORT:
		switch (irand (8))
		{
		case 0: n = (float) sv.time; break;
		case 1: n = nextafterf ((float) sv.time, INFINITY); break;
		case 2: n = nextafterf ((float) sv.time, -INFINITY); break;
		case 3: n = 0; break;
		case 4: n = (float) sv.time + frand (0, 5); break;
		case 5: n = quiet ? 0 : gen_float (); break;
		default: n = (float) sv.time - frand (0, 100); break;
		}
		if (calm)
			n = 0;	/* sv.time is never negative */
		note (n);	/* old_v's is copied, never compared */
		put_float (nv, fd->ofs, n);
		put_float (ov, fd->ofs, quiet || chance (50) ? n : gen_float ());
		return;
	case K_FLOAT:
		if (quiet)
		{
			int	save = allow_nonfinite;
			allow_nonfinite = 0;
			o = n = gen_float ();
			allow_nonfinite = save;
		}
		else
		{
			o = gen_float ();
			switch (irand (10))
			{
			case 0: case 1: case 2: case 3: case 4: n = o; break;
			case 5: n = o == 0 ? -o : nextafterf (o, chance (50) ? INFINITY : -INFINITY); break;
			default: n = gen_float (); break;
			}
		}
		note (o);
		note (n);
		put_float (ov, fd->ofs, o);
		put_float (nv, fd->ofs, n);
		return;
	case K_INT:
		switch (irand (5))
		{
		case 0: oi = (int) rnd (); break;
		case 1: oi = -1 - irand (3); break;
		default: oi = irand (300); break;
		}
		ni = quiet || chance (55) ? oi : chance (50) ? oi + 1 : (int) rnd ();
		put_int (ov, fd->ofs, oi);
		put_int (nv, fd->ofs, ni);
		return;
	default:	/* K_STRING */
		oi = irand (NSTR);
		ni = quiet || chance (55) ? oi : irand (NSTR);
		put_int (ov, fd->ofs, oi);
		put_int (nv, fd->ofs, ni);
		return;
	}
}

static void gen_client (void)
{
	byte	*p;
	size_t	k;
	int	i;

	/* the compared window of client_t, random; the rest stays zero */
	p = (byte *) &client_init + offsetof (client_t, old_v) - CL_WINDOW;
	for (k = 0; k < CL_WINDOW + sizeof (client_t) - offsetof (client_t, old_v); k++)
		p[k] = (byte) rnd ();
	p = (byte *) &edict_init;
	for (k = 0; k < sizeof (edict_t); k++)
		p[k] = (byte) rnd ();
	/* a fifth of the time, the fields the call does not diff agree too */
	if (chance (20))
		memcpy (&edict_init.v, &client_init.old_v, sizeof (entvars_t));

	switch (irand (10))
	{
	case 0: client_init.send_all_v = true; break;
	case 1: { int r = (int) rnd (); memcpy (&client_init.send_all_v, &r, sizeof (r)); } break;
	default: client_init.send_all_v = false; break;
	}

	sv.time = chance (10) ? 0 : (double) frand (0, 20000) + (double) rnd () / 4294967296.0;
	/* a fifth of the cases quiet throughout; a quarter sparse, where one to
	 * three fields are drawn as usual and the rest are quiet with
	 * teleport_time in the past, so sc1 or sc2 alone is sent */
	mode = irand (100);
	mode = mode < 20 ? 1 : mode < 45 ? 2 : 0;
	memset (picked, 0, sizeof (picked));
	for (i = 1 + irand (3); mode == 2 && i > 0; i--)
		picked[irand (NFIELD)] = 1;
	for (i = 0; i < NFIELD; i++)
	{
		quiet = mode == 1 || (mode == 2 && !picked[i]);
		calm = mode == 2 && !picked[i];
		gen_pair (&fields[i], &edict_init.v, &client_init.old_v);
	}
}

/* --- running a side ----------------------------------------------------------- */

static sizebuf_t	msgs[3];
static byte		msgdata[3][MSGMAX];
static byte		msginit[MSGMAX];
static sizebuf_t	msgproto;

static void gen_msg (void)
{
	int	i;

	memset (&msgproto, 0, sizeof (msgproto));
	msgproto.name = "harness";
	msgproto.maxsize = chance (75) ? 1000 + irand (MSGMAX - 1000 + 1) : irand (300);
	msgproto.cursize = chance (60) ? irand (16) : irand (msgproto.maxsize + 1);
	if (msgproto.cursize > msgproto.maxsize)
		msgproto.cursize = msgproto.maxsize;
	msgproto.allowoverflow = chance (40);
	msgproto.overflowed = chance (5);
	for (i = 0; i < MSGMAX; i++)
		msginit[i] = (byte) rnd ();
}

static void begin (int s)
{
	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	fatal_hit[s] = 0;
}

static void run_side (int s)
{
	size_t	from = offsetof (client_t, old_v) - CL_WINDOW;

	begin (s);
	memcpy ((byte *) &clients[s] + from, (byte *) &client_init + from, sizeof (client_t) - from);
	edicts[s] = edict_init;
	msgs[s] = msgproto;
	msgs[s].data = msgdata[s];
	memcpy (msgdata[s], msginit, MSGMAX);
	fatal_armed = 1;
	if (setjmp (fatal_jmp) == 0)
	{
		if (s == SIDE_C)
			c_SV_WriteInventory (&clients[s], &edicts[s], &msgs[s]);
		else if (s == SIDE_F)
			f_SV_WriteInventory (&clients[s], &edicts[s], &msgs[s]);
		else
			SV_WriteInventory (&clients[s], &edicts[s], &msgs[s]);
	}
	fatal_armed = 0;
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

static int same_client (int a, int b)
{
	size_t	from = offsetof (client_t, old_v) - CL_WINDOW;

	return !memcmp ((byte *) &clients[a] + from, (byte *) &clients[b] + from, sizeof (client_t) - from);
}

static int same_side (int a, int b)
{
	return fatal_hit[a] == fatal_hit[b]
		&& loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a])
		&& msgs[a].cursize == msgs[b].cursize
		&& msgs[a].overflowed == msgs[b].overflowed
		&& !memcmp (msgdata[a], msgdata[b], (size_t) msgproto.maxsize)
		&& same_client (a, b)
		&& !memcmp (&edicts[a], &edicts[b], sizeof (edict_t));
}

/* --- outcomes ----------------------------------------------------------------- */

enum {
	O_CASES, O_SEND_ALL, O_SEND_ALL_ODD, O_QUIET_END, O_MESSAGE, O_SZFATAL, O_OVERFLOWED,
	O_TEST1, O_TEST2, O_TEST4, O_TEST8, O_TEST16, O_TEST32, O_TEST64, O_TEST128,
	O_INT_MIN, O_BYTE_WRAP, O_EMPTY_STRING, O_SC1_ONLY, O_SC2_ONLY, O_SC_BOTH,
	O_FIELD0
};
#define O_NUM	(O_FIELD0 + NFIELD)
static const char *outcome_names[O_FIELD0] = {
	"cases", "send_all", "send_all_odd", "quiet_end", "message", "sz_fatal", "overflowed",
	"test1", "test2", "test4", "test8", "test16", "test32", "test64", "test128",
	"int_min", "byte_wrap", "empty_string", "sc1_only", "sc2_only", "sc_both"
};
static long	outcomes[O_NUM];

static void fail_walk (long i, int at, int end)
{
	printf ("harness bug: case #%ld: the C message does not walk (at %d of %d)\n", i, at, end);
	mismatches++;
}

/* walk the C side's message as a client would, counting what it carried; a
 * walk that does not end on cursize is a harness bug */
static void walk (long i)
{
	const byte	*p = msgdata[SIDE_C];
	int		at = msgproto.cursize, end = msgs[SIDE_C].cursize;
	unsigned	sc[3] = { 0, 0, 0 };
	int		test, k;

	if (at == end)
	{
		outcomes[O_QUIET_END]++;
		return;
	}
	outcomes[O_MESSAGE]++;
	if (end - at < 2 || p[at] != svc_update_inv)
	{
		fail_walk (i, at, end);
		return;
	}
	test = p[at + 1];
	at += 2;
	for (k = 0; k < 8; k++)
	{
		if (!(test & (1 << k)))
			continue;
		outcomes[O_TEST1 + k]++;
		if (at >= end)
		{
			fail_walk (i, at, end);
			return;
		}
		sc[1 + k / 4] |= (unsigned) p[at++] << (8 * (k % 4));
	}
	outcomes[!sc[2] ? O_SC1_ONLY : !sc[1] ? O_SC2_ONLY : O_SC_BOTH]++;
	for (k = 0; k < NFIELD; k++)
	{
		const field_t	*fd = &fields[k];
		const byte	*nv = (const byte *) &edict_init.v + fd->ofs;
		float		f;
		int		n = 0;

		if (!(sc[fd->sc] & (unsigned) fd->bit))
			continue;
		outcomes[O_FIELD0 + k]++;
		memcpy (&f, nv, sizeof (f));
		switch (fd->write)
		{
		case W_BYTE: n = 1; break;
		case W_SHORT: n = 2; break;
		case W_LONG: case W_FLOAT: n = 4; break;
		case W_STRING:
			n = (int) strnlen ((const char *) p + at, (size_t) (end - at)) + 1;
			if (n == 1)
				outcomes[O_EMPTY_STRING]++;
			break;
		default: break;
		}
		if (fd->kind == K_FLOAT && fd->write != W_FLOAT)
		{
			if (isnan (f) || f >= 2147483648.0f || f < -2147483648.0f)
				outcomes[O_INT_MIN]++;
			else if (fd->write == W_BYTE && (f >= 256.0f || f <= -1.0f))
				outcomes[O_BYTE_WRAP]++;
		}
		if (at + n > end)
		{
			fail_walk (i, at, end);
			return;
		}
		at += n;
	}
	if (at != end)
		fail_walk (i, at, end);
}

static void tally (long i)
{
	int	sa;

	outcomes[O_CASES]++;
	memcpy (&sa, &client_init.send_all_v, sizeof (sa));
	if (sa)
	{
		outcomes[O_SEND_ALL]++;
		if (sa != 1)
			outcomes[O_SEND_ALL_ODD]++;
	}
	if (fatal_hit[SIDE_C])
	{
		if (strstr (logs[SIDE_C], "SZ_GetSpace"))
			outcomes[O_SZFATAL]++;
		return;
	}
	if (msgs[SIDE_C].overflowed && !msgproto.overflowed)
	{
		outcomes[O_OVERFLOWED]++;
		return;
	}
	if (msgs[SIDE_C].overflowed)
		return;
	walk (i);
}

/* --- main --------------------------------------------------------------------- */

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_fin = 0, fin = 0, fm_bytes = 0, fm_inf = 0, inf = 0, fm_nan = 0, nan_cases = 0;
	int	j;

	if (SvEntsHw_TargetFacts.entvars_size != sizeof (entvars_t)
	 || SvEntsHw_TargetFacts.client_old_v != offsetof (client_t, old_v)
	 || SvEntsHw_TargetFacts.sc2_flags != SC2_FLAGS
	 || sizeof (client_init.send_all_v) != sizeof (int)
	 || NFIELD > (int) (sizeof (picked) / sizeof (picked[0])))
	{
		printf ("sv_ents_hw differential harness (g3): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: entvars_t, client_t and the facts table agree\n");

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x3c6ef372fe94f82bull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		nonfinite = has_nan = 0;
		allow_nonfinite = chance (20) ? 1 + chance (40) : 0;

		gen_strings ();
		gen_client ();
		gen_msg ();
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
				snprintf (what, sizeof (what), "message byte %d: C %d, Rust %d", at,
					msgdata[SIDE_C][at], msgdata[SIDE_RUST][at]);
			}
			else if (!same_client (SIDE_C, SIDE_RUST))
				snprintf (what, sizeof (what), "the client_t (old_v, send_all_v or near them)");
			else if (memcmp (&edicts[SIDE_C], &edicts[SIDE_RUST], sizeof (edict_t)))
				snprintf (what, sizeof (what), "the edict");
			else
				snprintf (what, sizeof (what), "the call log");
			mismatch (i, what);
		}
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

	printf ("outcomes:");
	for (j = 0; j < O_FIELD0; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	for (j = 0; j < NFIELD; j++)
		printf (" %s=%ld", fields[j].name, outcomes[O_FIELD0 + j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases (%ld bytes); counted, not enforced\n",
		fm, i, fm_bytes);
	printf ("engine flags: of those, with every compared input finite: %ld of %ld cases\n", fm_fin, fin);
	printf ("engine flags: with an infinity and no NaN: %ld of %ld cases; with a NaN: %ld of %ld cases\n",
		fm_inf, inf, fm_nan, nan_cases);

	if (mismatches)
	{
		printf ("sv_ents_hw differential harness (g3): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_ents_hw differential harness (g3): PASS (%ld cases, byte for byte: the message, cursize, overflowed, every PR_GetString, console and fatal call, client_t's old_v and send_all_v and the edict)\n", i);
	return 0;
}
