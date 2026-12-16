/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h1_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's scoreboard and userinfo functions (sv_main.c's SV_CalcPing,
 * SV_FullClientUpdate and SV_ExtractFromUserinfo, #469 slice H1), in one
 * binary.
 *
 * run_h1_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c and
 * common/qsnprint.c compiled in, and links the C original twice: c_*, built
 * as plain IEEE C, which the Rust must match byte for byte, and f_*, built
 * with the engine's -O2 -ffast-math, whose differences from c_* are counted
 * and printed but not enforced (see sv_main_hw.rs).  Both C copies call the
 * Rust info_str, strlcpy, msg_io and sizebuf ports, as hwsv does.
 *
 * Each case, from one seed: 32 clients in svs.clients, each one's members
 * before frames[] random bytes, then a state (most spawned), a name and a
 * userinfo; the name of the client under SV_ExtractFromUserinfo is drawn
 * from a pool built to collide (case, the "(n)" and "(nn)" prefixes,
 * "console", "unnamed", spaces before, after and only, the empty name, a
 * missing key, names past 63 and 79 characters, high and control bytes, a
 * quote), and the other clients' names are drawn to match it, its trimmed
 * form and its "(1)" ... "(12)" renames; its userinfo has rate, playerclass
 * and msg keys from pools across every clamp, `_' keys, and in some cases
 * filler that leaves it nearly full, so the renames fail.  Before #679 the
 * C then looped forever; now it must not, and a call that prints 64 console
 * lines or renames past RENAME_CAP fails the run.  Its edict's health and level, its
 * playerclass and portals, dmMode, the siege globals and sv_highchars vary.
 * The four Info_ValueForKey buffers are filled with the same seeded junk
 * before each side, and the rotation set to the same slot, so a read past a
 * value's terminator would read the same bytes on each side.  Every rename
 * must start from the name the last comparison matched, stripped of a "(n)"
 * or "(nn)" by the #679 rule, and the extracted name must be no other
 * spawned client's.
 * SV_FullClientUpdate writes another (or the same) client to a sizebuf of
 * random size, fill and allowoverflow, with siege on and off and the limits,
 * loss counts, sv.time, realtime and connection_started across the float
 * conversions; SV_CalcPing reads a third client's 64 frames, none, some or
 * all with a ping, and NaN and the infinities in a fifth of the cases.
 *
 * Compared, after each of the three calls: every console line, fatal call
 * and q_snprintf call in order (with its format and result), the whole of
 * the extracted client before frames[], its netchan.rate (the one member
 * past them it writes) and its edict, the four Info_ValueForKey buffers and
 * the slot the rotation stands on, the sizebuf's every byte to maxsize,
 * cursize and overflowed flag, and SV_CalcPing's int.  After the three runs
 * the other 31 clients (before frames[], and netchan.rate) and their edicts
 * must be as they were.
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_main_hw_target.h"

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice; the Rust's prototypes are server.h's */
int	c_SV_CalcPing (client_t *cl);
int	f_SV_CalcPing (client_t *cl);
void	c_SV_FullClientUpdate (client_t *client, sizebuf_t *buf);
void	f_SV_FullClientUpdate (client_t *client, sizebuf_t *buf);
void	c_SV_ExtractFromUserinfo (client_t *cl);
void	f_SV_ExtractFromUserinfo (client_t *cl);

/* the engine's storage */
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
sizebuf_t	net_message;
double		realtime;
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};
cvar_t		sv_highchars = {"sv_highchars", "1", CVAR_NONE};
/* sv_main_hw_target.c hands slices H2 and H3 their addresses and
 * sv_fraglogfile; none of these calls reads them */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_fraglogfile;
/* and SpectatorDisconnect, which it reads for slice H4a */
func_t		SpectatorDisconnect;
/* and sv_protocol, maxclients and maxspectators, which it reads for slice
 * H4b */
int		sv_protocol;
cvar_t		maxclients = {"maxclients", "8", CVAR_SERVERINFO};
cvar_t		maxspectators = {"maxspectators", "8", CVAR_SERVERINFO};
/* and, for slice I1, master_adr, sv_logfile and host_parms (com_argc and
 * com_argv), which sv_main_hw_target.c also reads; none of these calls
 * does */
netadr_t	master_adr[MAX_MASTERS];
FILE		*sv_logfile;
quakeparms_t	*host_parms;
/* and, for slice I2, localmodels, host_hunklevel and host_initialized,
 * which sv_main_hw_target.c also reads; none of these calls does */
char		localmodels[MAX_MODELS][8];
int		host_hunklevel;
qboolean	host_initialized;
static float	def_losses, att_losses;

#define MSGMAX		1024
#define LOGMAX		65536
#define HEAD		offsetof (client_t, frames)
#define CONSOLE_CAP	64	/* console lines in one call before it counts as endless */
#define RENAME_CAP	MAX_CLIENTS	/* renames in one call: each is a new "(k)" and at most 31 others hold a name (#679) */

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

/* per case: whether a float the calls convert to int is finite but past the
 * int range (undefined in C) */
static int	past_int;
static void note_range (double d)
{
	past_int |= isfinite (d) && (d >= 2147483648.0 || d <= -2147483649.0);
}

static float note (float f)
{
	nonfinite |= isnan (f) || isinf (f);
	has_nan |= isnan (f);
	return f;
}

static double noted (double d)
{
	nonfinite |= isnan (d) || isinf (d);
	has_nan |= isnan (d);
	return d;
}

static float odd_float (void)
{
	float	f;
	uint32_t	u;

	switch (allow_nonfinite == 2 ? 3 + irand (2) : irand (5))
	{
	case 0: return NAN;
	case 1: return -NAN;
	case 2:
		u = 0x7f800001u | (rnd () & 0x3fffff);
		memcpy (&f, &u, sizeof (f));
		return f;
	case 3: return INFINITY;
	default: return -INFINITY;
	}
}

static float pick (const float *pool, int n, float lo, float hi)
{
	if (allow_nonfinite && chance (8))
		return note (odd_float ());
	if (chance (25))
		return frand (lo, hi);
	return pool[irand (n)];
}
#define PICK(pool, lo, hi)	pick (pool, (int) (sizeof (pool) / sizeof (pool[0])), lo, hi)

static double pick_d (const double *pool, int n)
{
	if (allow_nonfinite && chance (8))
		return noted ((double) odd_float ());
	if (chance (25))
		return (double) frand (-1e6f, 1e6f) * (chance (50) ? 1.0 : 1.000001);
	return pool[irand (n)];
}
#define PICK_D(pool)	pick_d (pool, (int) (sizeof (pool) / sizeof (pool[0])))

static const float	p_level[] = { 0.0f, -0.0f, 1.0f, 5.0f, 31.0f, 32.0f, 33.5f, -1.0f, -31.5f, 255.0f, 2147483520.0f };
static const float	p_health[] = { 0.0f, -0.0f, 1.0f, 100.0f, -1.0f, -50.0f, 1e-30f, -1e-30f, 1e-45f };
static const float	p_limit[] = { 0.0f, -0.0f, 1.0f, 0.5f, 1.5f, -0.5f, -1.5f, 20.0f, 255.0f, 255.5f, 256.0f, 1e9f, 2147483520.0f, -2147483648.0f };
static const float	p_loss[] = { 0.0f, -0.0f, 1.0f, 3.0f, 255.0f, 256.0f, 257.9f, -1.0f, -1.5f, 2147483520.0f, 0.99f };
/* finite, past the int range: the conversions are undefined in C */
static const float	p_past[] = { 3e9f, -3e9f, 2147483648.0f, -2147483904.0f, 1e20f, -1e30f };
#define PICKW(pool, lo, hi)	(chance (4) ? PICK (p_past, 2147483648.0f, 4294967296.0f) : PICK (pool, lo, hi))
static const double	p_time[] = { 0.0, -0.0, 1.0, 0.1, 1e-300, 123.456789, 86400.5, 3.4028235677973366e38, 3.5e38, 1e300, -1e300, 4e9, 16777217.0 };
static const float	p_ping[] = { 0.0f, 0.0f, -0.0f, 0.05f, 0.1f, 0.033f, 0.2f, 1.0f, -0.1f, 1e-45f, 0.0001f, 0.0625f, 0.3f };
/* past what ping * 1000 holds in an int, once the mean is taken */
static const float	p_ping_huge[] = { 2.5e6f, 3e7f, 1e30f, 3.4e38f };
static const int	p_class[] = { 0, 1, 2, 3, 4, 5, 6, 7, -1, 32, 0x7ffffff, 0x8000000, -0x8000000, INT32_MIN, INT32_MAX, 255 };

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
static int	fatal_hit[3][3];	/* per side, per call */
static int	stage;
static int	console_lines;

static FUNC_NORETURN void stop (const char *tag)
{
	fatal_hit[side][stage] = 1;
	if (!fatal_armed)
	{
		fprintf (stderr, "harness bug: an unarmed %s: %s\n", tag, logs[side]);
		abort ();
	}
	longjmp (fatal_jmp, 1);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("\n");
	if (++console_lines >= CONSOLE_CAP)
	{
		logf_ ("ENDLESS\n");
		stop ("endless loop");
	}
}

static FUNC_NORETURN void fatal (const char *tag, const char *fmt, va_list ap)
{
	logf_ ("%s: ", tag);
	logv (fmt, ap);
	logf_ ("\n");
	stop (tag);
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

/* info_str.rs reads sv_highchars through the cvar table */
cvar_t *Cvar_FindVar (const char *var_name)
{
	if (!strcmp (var_name, "sv_highchars"))
		return &sv_highchars;
	fprintf (stderr, "harness bug: Cvar_FindVar (%s)\n", var_name);
	abort ();
}

/* the second name of the last q_strcasecmp: in the duplicate loop, the
 * candidate the spawned client's name was compared with */
static char	last_cmp[3][64];

/* common.c's, as the engine compiles it */
int q_strcasecmp (const char * s1, const char * s2)
{
	const char * p1 = s1;
	const char * p2 = s2;
	char c1, c2;

	snprintf (last_cmp[side], sizeof (last_cmp[side]), "%s", s2);

	if (p1 == p2)
		return 0;

	do
	{
		c1 = q_tolower (*p1++);
		c2 = q_tolower (*p2++);
		if (c1 == '\0')
			break;
	} while (c1 == c2);

	return (int)(c1 - c2);
}

/* The four Info_ValueForKey buffers, found at startup. */
static const char	*slot[4];

/* the renames: q_snprintf is the real common/qsnprint.c, wrapped
 * (-Wl,--wrap=q_snprintf) to log each call */
static int	renames[3], strip3[3], strip4[3], stale[3];

int __wrap_q_snprintf (char *str, size_t size, const char *format, ...)
{
	va_list	ap;
	int	ret, k;

	va_start (ap, format);
	ret = q_vsnprintf (str, size, format, ap);
	va_end (ap);
	logf_ ("SNPRINTF %zu \"%s\" -> %d \"%s\"\n", size, format, ret, size ? str : "");

	if (!strcmp (format, "(%d)%-.40s"))
	{
		const char	*ptr;

		/* a rename that never ends without printing: only a broken port */
		if (++renames[side] > RENAME_CAP)
		{
			logf_ ("ENDLESS RENAMES\n");
			stop ("endless rename loop");
		}
		va_start (ap, format);
		(void) va_arg (ap, int);
		ptr = va_arg (ap, const char *);
		va_end (ap);
		/* the rename strips the duplicate it was compared as: "(n)" or
		 * "(nn)" read no further than that name goes; anything else is a
		 * stale read (#679) */
		{
			const char	*lc = last_cmp[side];

			k = 0;
			if (lc[0] == '(' && lc[1])
			{
				if (lc[2] == ')')
					k = 3;
				else if (lc[2] && lc[3] == ')')
					k = 4;
			}
			strip3[side] += k == 3;
			strip4[side] += k == 4;
			if (strcmp (ptr, lc + k))
				stale[side]++;
		}
	}
	return ret;
}

/* --- the Info_ValueForKey buffers ------------------------------------------------ */

static char	junkstr[4][520];

static void find_slots (void)
{
	int	k, j;

	for (k = 0; k < 4; k++)
		slot[k] = Info_ValueForKey ("\\k\\v", "k");
	for (k = 0; k < 4; k++)
		for (j = k + 1; j < 4; j++)
			if (slot[k] == slot[j])
			{
				fprintf (stderr, "harness bug: Info_ValueForKey has fewer than four buffers\n");
				abort ();
			}
}

/* the slot the next Info_ValueForKey call writes */
static int next_slot (void)
{
	const char	*r = Info_ValueForKey ("\\k\\v", "k");
	int		k;

	for (k = 0; k < 4; k++)
		if (r == slot[k])
			return (k + 1) % 4;
	fprintf (stderr, "harness bug: Info_ValueForKey returned no buffer\n");
	abort ();
}

/* fill the four buffers with this case's junk and leave the rotation so the
 * next call writes slot `start' */
static int	slot_start;
static void reset_slots (void)
{
	int	m, s;

	/* stand on slot_start - 1 */
	while (next_slot () != slot_start)
		;
	/* the probe wrote slot_start - 1, so the rotation stands there; four
	 * calls write slot_start .. slot_start + 3 and leave it where it was */
	for (m = 0; m < 4; m++)
	{
		s = (slot_start + m) % 4;
		Info_ValueForKey (junkstr[s], "k");
	}
}

static void gen_junk (void)
{
	static const char	jc[] = "()()))((ab ZZ09";
	int	k, i;

	for (k = 0; k < 4; k++)
	{
		memcpy (junkstr[k], "\\k\\", 3);
		for (i = 0; i < 511; i++)
			junkstr[k][3 + i] = chance (10) ? (char) (14 + irand (240)) : jc[irand ((int) sizeof (jc) - 1)];
		for (i = 3; i < 514; i++)
			if (junkstr[k][i] == '\\')
				junkstr[k][i] = '/';
		junkstr[k][514] = 0;
	}
	slot_start = irand (4);
}

/* string helpers for the generator, which does not go through the ports */
static void scat (char *dst, const char *src, size_t room)
{
	size_t	n = strlen (dst);

	if (n + 1 >= room)
		return;
	snprintf (dst + n, room - n, "%s", src);
}

/* --- the case ----------------------------------------------------------------- */

static edict_t	edicts[MAX_CLIENTS + 1];
static byte	heads_snap[MAX_CLIENTS][HEAD];
static edict_t	edicts_snap[MAX_CLIENTS + 1];
/* netchan.rate, the one member past frames[] SV_ExtractFromUserinfo writes */
static double	rates_snap[MAX_CLIENTS];

static int	kx, kf, kp;		/* the clients extracted, updated, pinged */
static sizebuf_t	msgproto;
static byte	msgfill[MSGMAX];

/* results, per side */
static byte	head_out[3][HEAD];
static double	rate_out[3];
static edict_t	edict_out[3];
static char	slots_out[3][4][512];
static int	slot_next[3];
static sizebuf_t	msgs[3];
static byte	msgdata[3][MSGMAX];
static int	ping_out[3];
static size_t	loglen_after[3][3];

/* inputs remembered for the outcome counts */
static char	in_name[256];
static int	name_checked, name_high;	/* name_agrees compared; a byte >= 128 in it */
static int	in_has_name;
static char	in_rate[32], in_class[32], in_msg[32];
static int	in_prefixed, in_rate_empty;
static int	in_nearly_full;
static int	fcu_siege;

static const char *const	name_pool[] = { "Bob", "bob", "BOB", "alice", "(1)bob", "(2)bob", "(12)bob",
	"(123)bob", "(1)", "(", "((", ")(", "(a)", "(ab)", "unnamed", "Unnamed", "console", "CONSOLE", "Console",
	"x", "player", "(9)player", "(10)player", "Paladin Of The Long Name Club X", "a\"b",
	"\"bob\"", "\"\"", "b\"ob", "(1\")bob", "Paladin Of The Long Name Club XYZ" };
static const char *const	rate_pool[] = { "0", "1", "499", "500", "501", "2500", "9999", "10000", "10001",
	"99999999999", "-5", "abc", "25k", " 700", "-2147483648" };
static const char *const	class_pool[] = { "0", "1", "2", "3", "4", "5", "6", "7", "-1", "x", "06", "2147483647",
	"99999999999", "5abc", "1" };
static const char *const	msg_pool[] = { "0", "1", "2", "3", "4", "-1", "abc", "99999999999" };

static const char	namechars[] = "abcdefgXYZ019 ()_-.!~\"";

/* a name for the client under SV_ExtractFromUserinfo */
static void gen_target_name (char *out, size_t room)
{
	char	body[256];
	int	n, i;

	switch (irand (10))
	{
	case 0: case 1: case 2: case 3:
		q_strlcpy (body, name_pool[irand ((int) (sizeof (name_pool) / sizeof (name_pool[0])))], sizeof (body));
		break;
	case 4:
		body[0] = 0;
		break;
	case 5:	/* long: past 63, sometimes past 79, now and then a control byte */
		n = 60 + irand (60);
		for (i = 0; i < n; i++)
			body[i] = chance (3) ? (char) (1 + irand (13)) : namechars[irand ((int) sizeof (namechars) - 1)];
		body[n] = 0;
		break;
	case 6:	/* high and control bytes */
		n = 1 + irand (10);
		for (i = 0; i < n; i++)
			body[i] = chance (50) ? (char) (1 + irand (13)) : (char) (128 + irand (128));
		body[n] = 0;
		break;
	default:
		n = irand (32);
		for (i = 0; i < n; i++)
			body[i] = namechars[irand ((int) sizeof (namechars) - 1)];
		body[n] = 0;
		break;
	}
	/* spaces before, after, or only */
	out[0] = 0;
	if (chance (25))
	{
		n = 1 + irand (3);
		for (i = 0; i < n; i++)
			scat (out, " ", room);
	}
	if (chance (5))
		body[0] = 0;
	scat (out, body, room);
	if (chance (25))
	{
		n = 1 + irand (3);
		for (i = 0; i < n; i++)
			scat (out, " ", room);
	}
}

/* the name as SV_ExtractFromUserinfo will look for it: trimmed */
static void trimmed (const char *in0, char *out, size_t room)
{
	char		in[256];
	const char	*p = in;
	size_t		n, j = 0;

	for (; *in0 && j < sizeof (in) - 1; in0++)	/* every `"' dropped (#679) */
		if (*in0 != '"')
			in[j++] = *in0;
	in[j] = 0;
	while (*p == ' ')
		p++;
	if (!*p)
		p = in;
	q_strlcpy (out, p, room);
	n = strlen (out);
	while (n > 1 && out[n - 1] == ' ')
		out[--n] = 0;
}

static void add_key (char *ui, const char *key, const char *value, size_t room)
{
	char	pair[300];

	snprintf (pair, sizeof (pair), "\\%s\\%s", key, value);
	if (strlen (ui) + strlen (pair) < room)
		scat (ui, pair, room);
}

static void gen_userinfo_other (char *ui)
{
	int	k, n = irand (5);

	ui[0] = 0;
	for (k = 0; k < n; k++)
	{
		char	key[8], val[24];

		snprintf (key, sizeof (key), "%sk%d", chance (30) ? "_" : (chance (10) ? "*" : ""), irand (100));
		snprintf (val, sizeof (val), "%x", rnd ());
		add_key (ui, key, val, MAX_INFO_STRING);
	}
	if (chance (40))
		add_key (ui, "name", "someone", MAX_INFO_STRING);
}

static void gen_case (void)
{
	int	k, i, n;
	client_t	*cl;
	char	ui[MAX_INFO_STRING + 64], tname[256];

	memset (ui, 0, sizeof (ui));
	gen_junk ();
	sv_highchars.integer = chance (80);
	dmMode.integer = chance (40) ? DM_SIEGE : irand (5);
	sv_globals.defLosses = chance (60) ? &def_losses : NULL;
	sv_globals.attLosses = &att_losses;
	def_losses = PICKW (p_loss, -300.0f, 300.0f);
	att_losses = PICKW (p_loss, -300.0f, 300.0f);
	timelimit.value = PICKW (p_limit, -300.0f, 300.0f);
	fraglimit.value = PICKW (p_limit, -300.0f, 300.0f);
	sv.time = PICK_D (p_time);
	realtime = PICK_D (p_time);

	kx = irand (MAX_CLIENTS);
	kf = chance (20) ? kx : irand (MAX_CLIENTS);
	kp = chance (20) ? kf : irand (MAX_CLIENTS);

	/* the extracted client's name, and the names the others take */
	gen_target_name (in_name, sizeof (in_name));
	in_has_name = !chance (4);
	trimmed (in_name, tname, sizeof (tname));
	if (!tname[0] || !q_strcasecmp (tname, "console"))
		q_strlcpy (tname, "unnamed", sizeof (tname));

	for (k = 0; k < MAX_CLIENTS; k++)
	{
		cl = &svs.clients[k];
		fill_random (cl, HEAD);
		fill_random (&edicts[k + 1], sizeof (edict_t));
		cl->edict = &edicts[k + 1];
		cl->state = chance (55) ? cs_spawned : (client_state_t) irand (4);
		cl->connection_started = PICK_D (p_time);
		fill_random (&cl->netchan.rate, sizeof (cl->netchan.rate));
		cl->playerclass = p_class[irand ((int) (sizeof (p_class) / sizeof (p_class[0])))];
		edicts[k + 1].v.level = PICKW (p_level, -100.0f, 100.0f);
		edicts[k + 1].v.health = PICK (p_health, -100.0f, 100.0f);

		/* names: the target's, its renames, or anything */
		switch (irand (8))
		{
		case 0: case 1:
			q_strlcpy (cl->name, tname, sizeof (cl->name));
			if (chance (30) && cl->name[0])
				cl->name[0] = (char) (isupper ((byte) cl->name[0]) ? tolower ((byte) cl->name[0]) : toupper ((byte) cl->name[0]));
			break;
		case 2: case 3:
		{
			char	t[64];

			snprintf (t, sizeof (t), "(%d)%-.40s", 1 + irand (chance (70) ? 3 : 12), tname);
			q_strlcpy (cl->name, t, sizeof (cl->name));
			break;
		}
		case 4:
			q_strlcpy (cl->name, name_pool[irand ((int) (sizeof (name_pool) / sizeof (name_pool[0])))], sizeof (cl->name));
			break;
		case 5:
			q_strlcpy (cl->name, chance (50) ? "unnamed" : "(1)unnamed", sizeof (cl->name));
			break;
		default:
			n = irand (31);
			for (i = 0; i < n; i++)
				cl->name[i] = namechars[irand ((int) sizeof (namechars) - 1)];
			cl->name[n] = 0;
			break;
		}
		gen_userinfo_other (ui);
		q_strlcpy (cl->userinfo, ui, sizeof (cl->userinfo));
	}

	/* the extracted client's userinfo */
	cl = &svs.clients[kx];
	ui[0] = 0;
	in_rate[0] = in_class[0] = in_msg[0] = 0;
	in_prefixed = 0;
	if (chance (50))
		add_key (ui, "_pw", "hunter2", MAX_INFO_STRING);
	if (chance (60))
		q_strlcpy (in_rate, rate_pool[irand ((int) (sizeof (rate_pool) / sizeof (rate_pool[0])))], sizeof (in_rate));
	if (chance (70))
		q_strlcpy (in_class, class_pool[irand ((int) (sizeof (class_pool) / sizeof (class_pool[0])))], sizeof (in_class));
	if (chance (50))
		q_strlcpy (in_msg, msg_pool[irand ((int) (sizeof (msg_pool) / sizeof (msg_pool[0])))], sizeof (in_msg));
	in_rate_empty = chance (5);
	if (in_rate_empty)	/* present but empty */
	{
		in_rate[0] = 0;
		add_key (ui, "rate", "", MAX_INFO_STRING);
	}
	/* the keys, in an order of their own */
	{
		int	order[4] = { 0, 1, 2, 3 };

		for (k = 3; k > 0; k--)
		{
			int	j = irand (k + 1), t = order[k];
			order[k] = order[j];
			order[j] = t;
		}
		for (k = 0; k < 4; k++)
			switch (order[k])
			{
			case 0:
				if (in_has_name)
				{
					/* the long ones go in raw: the cap is 195 bytes in all */
					char	pair[300];

					snprintf (pair, sizeof (pair), "\\name\\%s", in_name);
					if (strlen (ui) + strlen (pair) < MAX_INFO_STRING)
						scat (ui, pair, MAX_INFO_STRING);
					else
						in_has_name = 0;
				}
				break;
			case 1: if (in_rate[0]) add_key (ui, "rate", in_rate, MAX_INFO_STRING); break;
			case 2: if (in_class[0]) add_key (ui, "playerclass", in_class, MAX_INFO_STRING); break;
			default: if (in_msg[0]) add_key (ui, "msg", in_msg, MAX_INFO_STRING); break;
			}
	}
	/* filler: in some cases up to nearly full */
	in_nearly_full = chance (12);
	n = in_nearly_full ? 40 : irand (3);
	for (k = 0; k < n; k++)
	{
		char	key[8], val[24];
		int	len = in_nearly_full ? 1 + irand (12) : 6;

		snprintf (key, sizeof (key), "f%d", k);
		for (i = 0; i < len; i++)
			val[i] = (char) ('a' + irand (26));
		val[len] = 0;
		add_key (ui, key, val, MAX_INFO_STRING);
	}
	q_strlcpy (cl->userinfo, ui, sizeof (cl->userinfo));
	if (!in_has_name)
		in_name[0] = 0;
	cl->portals = chance (50) ? (chance (80) ? 1 : (int) rnd ()) : 0;

	/* the updated client: some `_' keys */
	cl = &svs.clients[kf];
	if (kf != kx)
	{
		ui[0] = 0;
		n = irand (8);
		for (k = 0; k < n; k++)
		{
			char	key[8], val[40];
			int	len = irand (30);

			snprintf (key, sizeof (key), "%s%d", chance (40) ? "_" : (chance (20) ? "*" : "k"), k);
			for (i = 0; i < len; i++)
				val[i] = (char) ('a' + irand (26));
			val[len] = 0;
			add_key (ui, key, val, MAX_INFO_STRING);
		}
		q_strlcpy (cl->userinfo, ui, sizeof (cl->userinfo));
	}
	in_prefixed = strstr (cl->userinfo, "\\_") != NULL || cl->userinfo[0] == '_';
	fcu_siege = dmMode.integer == DM_SIEGE && sv_globals.defLosses;

	/* the frames: the pinged and updated clients' */
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		int	mode = irand (5);	/* 0 no ping, 1 one or two, 4 some past the int range */

		if (k != kf && k != kp)
			continue;
		for (i = 0; i < UPDATE_BACKUP; i++)
		{
			float	t;

			switch (mode)
			{
			case 0: t = chance (50) ? 0.0f : -frand (0.0f, 1.0f); break;		/* none */
			case 1: t = chance (97) ? 0.0f : frand (0.0f, 0.5f); break;		/* one or two */
			default:
				t = mode == 4 && chance (3) ? PICK (p_ping_huge, 2e6f, 1e9f) : PICK (p_ping, -0.2f, 1.0f);
				break;
			}
			svs.clients[k].frames[i].ping_time = t;
		}
	}

	note_range (ceil (timelimit.value));
	note_range (ceil (fraglimit.value));
	note_range (def_losses);
	note_range (att_losses);
	note_range (edicts[kf + 1].v.level);
	for (k = 0; k < UPDATE_BACKUP; k++)
	{
		note_range (1000.0 * svs.clients[kf].frames[k].ping_time);
		note_range (1000.0 * svs.clients[kp].frames[k].ping_time);
	}

	/* the message */
	msgproto.allowoverflow = chance (50);
	msgproto.overflowed = 0;
	msgproto.maxsize = chance (70) ? MSGMAX : 1 + irand (300);
	msgproto.cursize = chance (60) ? 0 : irand (msgproto.maxsize + 1);
	msgproto.name = "msg";
	fill_random (msgfill, sizeof (msgfill));
}

static void snapshot (void)
{
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
	{
		memcpy (heads_snap[k], &svs.clients[k], HEAD);
		rates_snap[k] = svs.clients[k].netchan.rate;
	}
	memcpy (edicts_snap, edicts, sizeof (edicts));
}

static void restore (void)
{
	memcpy (&svs.clients[kx], heads_snap[kx], HEAD);
	svs.clients[kx].netchan.rate = rates_snap[kx];
	memcpy (&edicts[kx + 1], &edicts_snap[kx + 1], sizeof (edict_t));
	reset_slots ();
}

/* --- one side ------------------------------------------------------------------ */

static void run_side (int s)
{
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	renames[s] = strip3[s] = strip4[s] = stale[s] = 0;
	last_cmp[s][0] = 0;
	memset (fatal_hit[s], 0, sizeof (fatal_hit[s]));
	restore ();

	msgs[s] = msgproto;
	msgs[s].data = msgdata[s];
	memcpy (msgdata[s], msgfill, sizeof (msgfill));

	fatal_armed = 1;

	stage = 0;
	console_lines = 0;
	logf_ ("-- extract %d\n", kx);
	if (!setjmp (fatal_jmp))
	{
		switch (s)
		{
		case SIDE_C: c_SV_ExtractFromUserinfo (&svs.clients[kx]); break;
		case SIDE_F: f_SV_ExtractFromUserinfo (&svs.clients[kx]); break;
		default: SV_ExtractFromUserinfo (&svs.clients[kx]); break;
		}
	}
	memcpy (head_out[s], &svs.clients[kx], HEAD);
	memcpy (&rate_out[s], &svs.clients[kx].netchan.rate, sizeof (double));
	memcpy (&edict_out[s], &edicts[kx + 1], sizeof (edict_t));
	for (k = 0; k < 4; k++)
		memcpy (slots_out[s][k], slot[k], 512);
	slot_next[s] = next_slot ();
	loglen_after[s][0] = loglen[s];

	stage = 1;
	console_lines = 0;
	logf_ ("-- update %d\n", kf);
	if (!setjmp (fatal_jmp))
	{
		switch (s)
		{
		case SIDE_C: c_SV_FullClientUpdate (&svs.clients[kf], &msgs[s]); break;
		case SIDE_F: f_SV_FullClientUpdate (&svs.clients[kf], &msgs[s]); break;
		default: SV_FullClientUpdate (&svs.clients[kf], &msgs[s]); break;
		}
	}
	loglen_after[s][1] = loglen[s];

	stage = 2;
	console_lines = 0;
	switch (s)
	{
	case SIDE_C: ping_out[s] = c_SV_CalcPing (&svs.clients[kp]); break;
	case SIDE_F: ping_out[s] = f_SV_CalcPing (&svs.clients[kp]); break;
	default: ping_out[s] = SV_CalcPing (&svs.clients[kp]); break;
	}
	logf_ ("-- ping %d: %d\n", kp, ping_out[s]);

	fatal_armed = 0;
}

static int same_side (int a, int b)
{
	return !strcmp (logs[a], logs[b])
		&& !memcmp (fatal_hit[a], fatal_hit[b], sizeof (fatal_hit[a]))
		&& !memcmp (head_out[a], head_out[b], HEAD)
		&& !memcmp (&rate_out[a], &rate_out[b], sizeof (double))
		&& !memcmp (&edict_out[a], &edict_out[b], sizeof (edict_t))
		&& !memcmp (slots_out[a], slots_out[b], sizeof (slots_out[a]))
		&& slot_next[a] == slot_next[b]
		&& msgs[a].cursize == msgs[b].cursize
		&& msgs[a].overflowed == msgs[b].overflowed
		&& !memcmp (msgdata[a], msgdata[b], (size_t) msgproto.maxsize)
		&& ping_out[a] == ping_out[b];
}

/* which call's results part the C from the -ffast-math C: 0 the extract
 * (the client, its edict, the buffers and the log to that point), 1 the
 * update (the message and the log to that point), 2 the ping */
static int call_differs (int call)
{
	switch (call)
	{
	case 0:
		return loglen_after[SIDE_C][0] != loglen_after[SIDE_F][0]
			|| memcmp (logs[SIDE_C], logs[SIDE_F], loglen_after[SIDE_C][0])
			|| fatal_hit[SIDE_C][0] != fatal_hit[SIDE_F][0]
			|| memcmp (head_out[SIDE_C], head_out[SIDE_F], HEAD)
			|| memcmp (&rate_out[SIDE_C], &rate_out[SIDE_F], sizeof (double))
			|| memcmp (&edict_out[SIDE_C], &edict_out[SIDE_F], sizeof (edict_t))
			|| memcmp (slots_out[SIDE_C], slots_out[SIDE_F], sizeof (slots_out[0]))
			|| slot_next[SIDE_C] != slot_next[SIDE_F];
	case 1:
		return loglen_after[SIDE_C][1] - loglen_after[SIDE_C][0] != loglen_after[SIDE_F][1] - loglen_after[SIDE_F][0]
			|| memcmp (logs[SIDE_C] + loglen_after[SIDE_C][0], logs[SIDE_F] + loglen_after[SIDE_F][0],
				loglen_after[SIDE_C][1] - loglen_after[SIDE_C][0])
			|| fatal_hit[SIDE_C][1] != fatal_hit[SIDE_F][1]
			|| msgs[SIDE_C].cursize != msgs[SIDE_F].cursize
			|| msgs[SIDE_C].overflowed != msgs[SIDE_F].overflowed
			|| memcmp (msgdata[SIDE_C], msgdata[SIDE_F], (size_t) msgproto.maxsize);
	default:
		return ping_out[SIDE_C] != ping_out[SIDE_F];
	}
}

/* HARNESS_DIAG: where the -ffast-math C parts from the IEEE C */
static void diag (long i, int call)
{
	int	at = 0;

	if (call == 1 && !fatal_hit[SIDE_C][1] && !fatal_hit[SIDE_F][1])
	{
		while (at < msgproto.maxsize && msgdata[SIDE_C][at] == msgdata[SIDE_F][at])
			at++;
		printf ("DIAG case #%ld update: message byte %d (from %d, cursize %d): C %d, fast %d; siege %d, timelimit %a fraglimit %a def %a att %a sv.time %a realtime %a started %a\n",
			i, at, msgproto.cursize, msgs[SIDE_C].cursize, msgdata[SIDE_C][at], msgdata[SIDE_F][at], fcu_siege,
			timelimit.value, fraglimit.value, def_losses, att_losses, sv.time, realtime,
			svs.clients[kf].connection_started);
	}
	else if (call == 0)
		printf ("DIAG case #%ld extract: health %a, playerclass key \"%s\"\n", i, edicts_snap[kx + 1].v.health, in_class);
	else
		printf ("DIAG case #%ld call %d\n", i, call);
}

/* the calls write the extracted client and its edict, and nothing else */
static int untouched (void)
{
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
	{
		if (k == kx)
			continue;
		if (memcmp (heads_snap[k], &svs.clients[k], HEAD)
		 || memcmp (&rates_snap[k], &svs.clients[k].netchan.rate, sizeof (double))
		 || memcmp (&edicts_snap[k + 1], &edicts[k + 1], sizeof (edict_t)))
			return 0;
	}
	return !memcmp (&edicts_snap[0], &edicts[0], sizeof (edict_t));
}

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_NAME_MISSING, O_NAME_EMPTY, O_LEAD, O_TRAIL, O_ALL_SPACES, O_RENAMED, O_LONG80,
	O_REFUSED64, O_CONSOLE, O_UNNAMED, O_DUP, O_DUP_CHAIN, O_STRIP3, O_STRIP4, O_STALE, O_ENDLESS,
	O_REFUSED_RENAME, O_LENGTH_EXCEEDED, O_QUOTE, O_QUOTE_DUP, O_QUOTE_REFUSED, O_HIGHCHARS_OFF,
	O_NAME_CHECKED, O_HIGH_NAME,
	O_RATE, O_RATE_LOW, O_RATE_HIGH, O_RATE_EMPTY,
	O_CLASS, O_CLASS_PALADIN, O_CLASS_SIEGE_HIGH, O_CLASS_RANGE0, O_CLASS_DEMON0, O_CLASS_REWRITE, O_CLASS_DEAD,
	O_MSG,
	O_FCU, O_SIEGE, O_SIEGE_NOPROGS, O_SZ_FATAL, O_OVERFLOWED, O_PREFIXED, O_SELF,
	O_PING_NONE, O_PING_MEAN, O_PING_INTMIN,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "name_missing", "name_empty", "lead", "trail", "all_spaces", "renamed", "long80",
	"refused64", "console", "unnamed", "dup", "dup_chain", "strip3", "strip4", "stale", "endless",
	"refused_rename", "length_exceeded", "quote", "quote_dup", "quote_refused", "highchars_off",
	"name_checked", "high_name",
	"rate", "rate_low", "rate_high", "rate_empty",
	"class", "class_paladin", "class_siege_high", "class_range0", "class_demon0", "class_rewrite", "class_dead",
	"msg",
	"update", "siege", "siege_noprogs", "sz_fatal", "overflowed", "prefixed", "self",
	"ping_none", "ping_mean", "ping_intmin",
};
static long	outcomes[O_NUM];

static void tally (void)
{
	const char	*log = logs[SIDE_C];
	size_t		len = strlen (in_name);
	int		cls;

	outcomes[O_CASES]++;
	if (!in_has_name)
		outcomes[O_NAME_MISSING]++;
	else if (!len)
		outcomes[O_NAME_EMPTY]++;
	if (len && in_name[0] == ' ' && strspn (in_name, " ") < len)
		outcomes[O_LEAD]++;
	if (len > 1 && in_name[len - 1] == ' ' && strspn (in_name, " ") < len)
		outcomes[O_TRAIL]++;
	if (len && strspn (in_name, " ") == len)
		outcomes[O_ALL_SPACES]++;
	if (len >= 80)
		outcomes[O_LONG80]++;
	if (strstr (log, "Keys and values must be < 64"))
		outcomes[O_REFUSED64]++;
	if (strstr (log, "Info string length exceeded"))
		outcomes[O_LENGTH_EXCEEDED]++;
	if (strchr (in_name, '"'))
		outcomes[O_QUOTE]++;
	if (strchr (in_name, '"') && renames[SIDE_C])
		outcomes[O_QUOTE_DUP]++;
	if (strstr (log, "Can't use keys or values with a \""))
		outcomes[O_QUOTE_REFUSED]++;
	if (!sv_highchars.integer)
		outcomes[O_HIGHCHARS_OFF]++;
	if (name_checked)
	{
		outcomes[O_NAME_CHECKED]++;
		if (name_high)
			outcomes[O_HIGH_NAME]++;
	}
	name_checked = name_high = 0;
	{
		char	t[256];

		trimmed (in_name, t, sizeof (t));
		if (strcmp (t, in_name))
			outcomes[O_RENAMED]++;
		if (!q_strcasecmp (t, "console"))
			outcomes[O_CONSOLE]++;
	}
	if (!strcmp ((const char *) head_out[SIDE_C] + offsetof (client_t, name), "unnamed"))
		outcomes[O_UNNAMED]++;
	if (renames[SIDE_C])
		outcomes[O_DUP]++;
	if (renames[SIDE_C] > 1)
		outcomes[O_DUP_CHAIN]++;
	if (strip3[SIDE_C])
		outcomes[O_STRIP3]++;
	if (strip4[SIDE_C])
		outcomes[O_STRIP4]++;
	if (stale[SIDE_C])
		outcomes[O_STALE]++;
	if (fatal_hit[SIDE_C][0])
	{
		outcomes[O_ENDLESS]++;
		return;
	}
	/* a rename the userinfo could not hold, and the loop went on past it */
	if (renames[SIDE_C])
	{
		const byte	*h = head_out[SIDE_C];

		if (strcmp ((const char *) h + offsetof (client_t, name),
			    Info_ValueForKey ((const char *) h + offsetof (client_t, userinfo), "name")))
			outcomes[O_REFUSED_RENAME]++;
	}
	if (in_rate[0])
	{
		int r = atoi (in_rate);
		outcomes[O_RATE]++;
		outcomes[O_RATE_LOW] += r < 500;
		outcomes[O_RATE_HIGH] += r > 10000;
	}
	else if (in_rate_empty)
		outcomes[O_RATE_EMPTY]++;
	if (in_class[0])
	{
		int		portals, siege = dmMode.integer == DM_SIEGE && sv_globals.defLosses;

		cls = atoi (in_class);
		outcomes[O_CLASS]++;
		if (cls > CLASS_DEMON && !siege)
			outcomes[O_CLASS_PALADIN]++;
		if (cls > CLASS_DEMON && cls <= MAX_PLAYER_CLASS && siege)
			outcomes[O_CLASS_SIEGE_HIGH]++;
		if (cls < 0 || (cls > MAX_PLAYER_CLASS && siege))
			outcomes[O_CLASS_RANGE0]++;
		memcpy (&portals, heads_snap[kx] + offsetof (client_t, portals), sizeof (portals));
		if (cls == CLASS_DEMON && !portals)
			outcomes[O_CLASS_DEMON0]++;
		if (edicts_snap[kx + 1].v.health > 0)
			outcomes[O_CLASS_REWRITE]++;
		else
			outcomes[O_CLASS_DEAD]++;
	}
	if (in_msg[0])
		outcomes[O_MSG]++;
}

static void tally_update (void)
{
	int	k, n = 0;

	if (kf == kx)
		outcomes[O_SELF]++;
	if (fatal_hit[SIDE_C][1])
	{
		outcomes[O_SZ_FATAL]++;
		return;
	}
	if (msgs[SIDE_C].overflowed && !msgproto.overflowed)
		outcomes[O_OVERFLOWED]++;
	outcomes[O_FCU]++;
	if (fcu_siege)
		outcomes[O_SIEGE]++;
	else if (dmMode.integer == DM_SIEGE)
		outcomes[O_SIEGE_NOPROGS]++;
	if (in_prefixed)
		outcomes[O_PREFIXED]++;
	for (k = 0; k < UPDATE_BACKUP; k++)
		n += svs.clients[kp].frames[k].ping_time > 0;
	if (!n)
		outcomes[O_PING_NONE]++;
	else
		outcomes[O_PING_MEAN]++;
	if (ping_out[SIDE_C] == INT32_MIN)
		outcomes[O_PING_INTMIN]++;
}

/* A name a client can put in its userinfo: every byte one the server keeps
 * as it is.  With sv_highchars 0 the connect path drops every byte outside
 * 32..127 and setinfo's Info_SetValueForStarKey masks to seven bits; with it
 * set, the connect token holds no byte below 33 (COM_Parse ends a word
 * there) and the setter drops 1..13.  Any other byte is the harness's own.
 * (Turning sv_highchars off while a client holds a high byte is the one way
 * past this, and the setter then masks 0xA2 to a `"' after refusing `"':
 * the name and the userinfo differ by that `"' alone.  #687.) */
static int sendable_name (const char *s)
{
	for ( ; *s; s++)
	{
		int	c = (byte) *s;

		if (!sv_highchars.integer && (c > 127 || c < 32))
			return 0;
		if (c <= 13)
			return 0;
	}
	return 1;
}

/* The client's name is the userinfo's, cut to sizeof (cl->name) - 1 bytes,
 * whether or not it was renamed (#679).  Not asked when the userinfo could not
 * take the last write: no room left ("Info string length exceeded"), or a
 * trimmed name of 64 or more refused with its `"' still in it and no rename
 * after.  Nor of a userinfo whose keys and values no longer pair up (an odd
 * count of `'): Info_SetValueForStarKey tests for an empty value before its
 * byte filter, so a value of only dropped bytes is stored as a key with
 * nothing after it, and the lookup then reads the wrong pair (#687).  Nor of
 * a name sendable_name says no client can send.
 * Before this check covered unrenamed names, a filter that read the byte
 * signed dropped every byte of 128 or more from the client's name while the
 * userinfo kept it, and nothing noticed. */
static int name_agrees (void)
{
	const byte	*h = head_out[SIDE_C];
	const char	*ui = (const char *) h + offsetof (client_t, userinfo), *c;
	char		want[sizeof (((client_t *) 0)->name)];
	int		slashes = 0;

	for (c = ui; *c; c++)
		slashes += *c == '\\';
	if ((slashes & 1) || strstr (logs[SIDE_C], "Info string length exceeded"))
		return 1;
	if (!renames[SIDE_C] && strstr (logs[SIDE_C], "Keys and values must be < 64"))
		return 1;
	if (!sendable_name (in_name))
		return 1;
	q_strlcpy (want, Info_ValueForKey (ui, "name"), sizeof (want));
	name_checked = 1;
	for (c = want; *c; c++)
		name_high |= (byte) *c >= 128;
	return !strcmp ((const char *) h + offsetof (client_t, name), want);
}

/* No other spawned or connecting client may have the extracted client's
 * name (#679, #688). */
static int unique_name (void)
{
	const char	*name = (const char *) head_out[SIDE_C] + offsetof (client_t, name);
	int		k;

	for (k = 0; k < MAX_CLIENTS; k++)
		if (k != kx && (svs.clients[k].state == cs_spawned || svs.clients[k].state == cs_connected)
		 && !q_strcasecmp (svs.clients[k].name, name))
			return 0;
	return 1;
}

/* --- main --------------------------------------------------------------------- */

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

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_fin = 0, fin = 0, fm_inf = 0, inf = 0, fm_nan = 0, nan_cases = 0;
	long	fm_call[3] = { 0, 0, 0 }, fm_call_fin[3] = { 0, 0, 0 }, fm_inrange = 0, inrange = 0, fm_extract_health = 0;
	int	j;

	if (SvMainHw_TargetFacts.client_size != sizeof (client_t)
	 || SvMainHw_TargetFacts.client_frames != HEAD
	 || SvMainHw_TargetFacts.client_netchan_rate != offsetof (client_t, netchan.rate)
	 || SvMainHw_TargetFacts.frame_ping_time != offsetof (client_frame_t, ping_time)
	 || SvMainHw_TargetFacts.v_next_playerclass != offsetof (entvars_t, next_playerclass)
	 || SvMainHw_TargetFacts.name_size != 32
	 || SvMainHw_TargetFacts.max_info_string != MAX_INFO_STRING || MAX_INFO_STRING != 196
	 || SvMainHw_TargetFacts.userinfo_size != MAX_INFO_STRING
	 || SvMainHw_TargetFacts.msg_updateuserinfo != svc_updateuserinfo
	 || SvMainHw_TargetFacts.update_backup != UPDATE_BACKUP
	 || SvMainHw_TargetFacts.max_clients != MAX_CLIENTS)
	{
		printf ("sv_main_hw differential harness (h1): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: client_t, client_frame_t, entvars_t and the facts table agree\n");

	find_slots ();

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x510e527fade682d1ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		nonfinite = has_nan = past_int = 0;
		allow_nonfinite = chance (20) ? 1 + chance (40) : 0;

		gen_case ();
		snapshot ();
		run_side (SIDE_C);
		run_side (SIDE_F);
		run_side (SIDE_RUST);

		if (!same_side (SIDE_C, SIDE_RUST))
		{
			char	what[200];
			int	at = 0;

			if (memcmp (fatal_hit[SIDE_C], fatal_hit[SIDE_RUST], sizeof (fatal_hit[0])))
				snprintf (what, sizeof (what), "a fatal or endless call: one side stopped and the other did not");
			else if (strcmp (logs[SIDE_C], logs[SIDE_RUST]))
				snprintf (what, sizeof (what), "the call log");
			else if (memcmp (head_out[SIDE_C], head_out[SIDE_RUST], HEAD))
			{
				while (head_out[SIDE_C][at] == head_out[SIDE_RUST][at])
					at++;
				snprintf (what, sizeof (what), "the extracted client, byte %d of client_t", at);
			}
			else if (memcmp (&rate_out[SIDE_C], &rate_out[SIDE_RUST], sizeof (double)))
				snprintf (what, sizeof (what), "the extracted client's netchan.rate");
			else if (memcmp (&edict_out[SIDE_C], &edict_out[SIDE_RUST], sizeof (edict_t)))
				snprintf (what, sizeof (what), "the extracted client's edict");
			else if (memcmp (slots_out[SIDE_C], slots_out[SIDE_RUST], sizeof (slots_out[0])) || slot_next[SIDE_C] != slot_next[SIDE_RUST])
				snprintf (what, sizeof (what), "the Info_ValueForKey buffers or rotation (C next %d, Rust next %d)", slot_next[SIDE_C], slot_next[SIDE_RUST]);
			else if (msgs[SIDE_C].cursize != msgs[SIDE_RUST].cursize || msgs[SIDE_C].overflowed != msgs[SIDE_RUST].overflowed)
				snprintf (what, sizeof (what), "cursize/overflowed: C %d/%d, Rust %d/%d",
					msgs[SIDE_C].cursize, msgs[SIDE_C].overflowed,
					msgs[SIDE_RUST].cursize, msgs[SIDE_RUST].overflowed);
			else if (memcmp (msgdata[SIDE_C], msgdata[SIDE_RUST], (size_t) msgproto.maxsize))
			{
				while (msgdata[SIDE_C][at] == msgdata[SIDE_RUST][at])
					at++;
				snprintf (what, sizeof (what), "message byte %d (from %d): C %d, Rust %d", at,
					msgproto.cursize, msgdata[SIDE_C][at], msgdata[SIDE_RUST][at]);
			}
			else
				snprintf (what, sizeof (what), "SV_CalcPing: C %d, Rust %d", ping_out[SIDE_C], ping_out[SIDE_RUST]);
			mismatch (i, what);
		}
		else if (!untouched ())
			mismatch (i, "a client or an edict the calls must not write");
		else if (!fatal_hit[SIDE_C][0] && !unique_name ())
			mismatch (i, "the extracted name is another spawned client's (#679)");
		else if (!fatal_hit[SIDE_C][0] && !name_agrees ())
			mismatch (i, "the client's name is not the userinfo's (#679)");
		else
		{
			tally ();
			tally_update ();
		}

		fin += !nonfinite;
		inrange += !nonfinite && !past_int;
		inf += nonfinite && !has_nan;
		nan_cases += has_nan;
		if (!same_side (SIDE_C, SIDE_F))
		{
			fm++;
			fm_fin += !nonfinite;
			fm_inrange += !nonfinite && !past_int;
			fm_inf += nonfinite && !has_nan;
			fm_nan += has_nan;
			for (j = 0; j < 3; j++)
				if (call_differs (j))
				{
					fm_call[j]++;
					fm_call_fin[j] += !nonfinite;
					fm_extract_health += j == 0 && !isnan (edicts_snap[kx + 1].v.health);
					if (getenv ("HARNESS_DIAG") && fm_call[j] <= 4)
						diag (i, j);
				}
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases; counted, not enforced\n",
		fm, i);
	printf ("engine flags: of those, with every generated input finite: %ld of %ld cases\n", fm_fin, fin);
	printf ("engine flags: finite, and every float converted to int inside the int range: %ld of %ld cases\n", fm_inrange, inrange);
	printf ("engine flags: with an infinity and no NaN: %ld of %ld cases; with a NaN: %ld of %ld cases\n",
		fm_inf, inf, fm_nan, nan_cases);
	printf ("engine flags: by call: SV_ExtractFromUserinfo %ld (%ld finite), SV_FullClientUpdate %ld (%ld finite), SV_CalcPing %ld (%ld finite)\n",
		fm_call[0], fm_call_fin[0], fm_call[1], fm_call_fin[1], fm_call[2], fm_call_fin[2]);
	printf ("engine flags: SV_ExtractFromUserinfo's, with a health that is not NaN: %ld\n", fm_extract_health);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (h1): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_hw differential harness (h1): PASS (%ld cases, byte for byte: the extracted client, its netchan.rate and its edict, the Info_ValueForKey buffers and rotation, the message, cursize, overflowed, SV_CalcPing's int, every console, q_snprintf and fatal call, and the other clients and edicts untouched)\n", i);
	return 0;
}
