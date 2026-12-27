/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h4b.c -- HexenWorld client connection requests (#469).
 * GENERATE records the C original, checking the same calls against
 * its engine-flags build. Replay links only the production Rust archive.
 * Both use hwsv's real target facts, initial state and callback recorder.
 * The static userid starts at zero and persists across cases.
 *
 * Each case, from one seed: the server's state (all MAX_CLIENTS clients as
 * SVC_DirectConnect, SV_DropClient, SV_FullClientUpdate and
 * SV_ExtractFromUserinfo read them: state, spectator, remote address, name,
 * userinfo, download, netchan.message, the edicts; sv.reliable_datagram;
 * the siege globals and the disconnect functions; sv_protocol; the
 * sv_highchars, maxclients and maxspectators cvars, ordinary, past
 * MAX_CLIENTS, negative and at the int range's ends; the two password
 * cvars), then one to four connection requests, each from an address drawn
 * from a few (so some reconnect), with a qport token and a userinfo token
 * built from the keys SVC_DirectConnect reads (spectator, password, *cap,
 * name) and others, in any order, with control and high characters,
 * malformed, and from short to past the 1024 bytes the C copies.
 *
 * The callees are the engine's where both sides can share them -- the Rust
 * archive's SV_DropClient, SV_FullClientUpdate, SV_ExtractFromUserinfo,
 * SZ_Init, MSG_WriteByte, q_strlcpy and Info_* -- and the harness's where
 * they reach the rest of the server, each recording its call: Cmd_Argv
 * (over the scripted tokens), CON_Printf, NET_AdrToString,
 * NET_CompareAdr, Netchan_OutOfBandPrint (formatting the packet's text),
 * Netchan_Setup and ED_ClearEdict (doing what the engine's do),
 * EDICT_NUM, Cvar_SetValueQuick (setting value and integer as the engine's
 * does), PR_ExecuteProgram, PR_GetString, fclose (wrapped) and Sys_Error,
 * which ends the case's calls when sv.reliable_datagram overflows without
 * allowoverflow.
 *
 * QuakeC.  SVC_DirectConnect runs SetNewParms and copies sv_globals.parm
 * into the new client's spawn_parms; a reconnect runs ClientDisconnect or
 * SpectatorDisconnect inside SV_DropClient.  The PR_ExecuteProgram stub
 * records each call with self, and then, by a per-case script: for
 * SetNewParms writes the parms (any bit pattern, NaNs and parm3's string_t
 * among them), and in some cases points sv_globals.parm elsewhere, flips
 * the new client's spectator flag or renames it; for a disconnect function
 * frees a client, takes the first free slot, flips a client's spectator
 * flag or moves maxclients and maxspectators.  Each changes something the C
 * reads after the call, so a port that read it before would differ.
 *
 * Recorded for each case: every call above in order with
 * its arguments; after each call every client whose fields differ from the
 * seeded ones, every client_t byte of the slot the call filled, the edicts'
 * frags and puzzle_inv1, sv.reliable_datagram, sv_globals.self and parm,
 * the sv_highchars, maxclients, maxspectators, password and
 * spectator_password cvars and sv_protocol; at the end of the case all
 * edicts and, in one case in 31, all of svs.  Every slot is filled with
 * 0xa5 outside the fields the seed sets, so a byte the C clears and a port
 * did not shows.
 *
 * Rust alone, before the cases: the guard on the Rust's stand-in for
 * `client_t temp', which no real client_t reaches, is called through
 * SvMainHw_TestClientTemp with sizeof (client_t), the buffer's size, one
 * byte more and SIZE_MAX, and must return the buffer for the first two and
 * stop in SV_Error for the others.
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_main_hw_target.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice (c_ref_h4b.c) */
void c_SVC_DirectConnect (void);
void f_SVC_DirectConnect (void);

/* the Rust */
void SVC_DirectConnect (void);
extern cvar_t	password, spectator_password;
size_t SvMainHw_TestClientTempSize (void);
size_t SvMainHw_TestNetAdrSize (void);
void *SvMainHw_TestClientTemp (size_t client_size);

/* the engine's storage the calls read, and what sv_main_hw_target.c reads
 * for the earlier slices */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_fraglogfile;
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
double		realtime;
func_t		SpectatorDisconnect;
int		sv_protocol;
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};
cvar_t		sv_highchars = {"sv_highchars", "1", CVAR_NONE};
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

static edict_t	edicts[MAX_CLIENTS + 1];
static int	g_self, g_clientdisconnect, g_setnewparms;
static float	def_losses, att_losses;
#define NPARMS		(NUM_SPAWN_PARMS + 4)
static uint32_t	parm_store[2][NPARMS];	/* sv_globals.parm, and where a script moves it */

#define MAXOPS		4
#define LOGMAX		(1 << 20)
#define NFILES		8
#define NADR		6
#define ARGMAX		1300
#define PATTERN		0xa5
#define CON_CAP		2000	/* console lines in one side's case: more is a harness bug */

static int	side;

/* fake download files: compared with NULL and passed to fclose only */
static long	fake_files[NFILES];

#include "records.h"

static void (*const side_fn[NSIDES]) (void) = {
#ifdef GENERATE
	c_SVC_DirectConnect, f_SVC_DirectConnect
#else
	SVC_DirectConnect
#endif
};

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

/* --- the log, per side ------------------------------------------------------ */

static char	logs[NSIDES][LOGMAX];
static size_t	loglen[NSIDES];
static int	con_lines;

static void logv (const char *fmt, va_list ap)
{
	static char	buf[16384];
	int		n = vsnprintf (buf, sizeof (buf), fmt, ap);

	if (n < 0 || (size_t) n >= sizeof (buf) || loglen[side] + (size_t) n + 1 >= LOGMAX)
	{
		fprintf (stderr, "harness bug: a log line of %d bytes, or the log is full\n", n);
		abort ();
	}
	memcpy (logs[side] + loglen[side], buf, (size_t) n);
	loglen[side] += (size_t) n;
	logs[side][loglen[side]] = 0;
}

static void logf_ (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
}

/* bytes as text, every byte outside 32..126 escaped */
static void log_bytes (const char *s, size_t n)
{
	static const char	hex[] = "0123456789abcdef";
	char		*o;
	size_t		i;

	if (loglen[side] + 4 * n + 1 >= LOGMAX)
	{
		fprintf (stderr, "harness bug: the log is full\n");
		abort ();
	}
	o = logs[side] + loglen[side];
	for (i = 0; i < n; i++)
	{
		byte	b = (byte) s[i];

		if (b >= 32 && b < 127 && b != '\\' && b != '"')
			*o++ = (char) b;
		else
		{
			*o++ = '\\';
			*o++ = 'x';
			*o++ = hex[b >> 4];
			*o++ = hex[b & 15];
		}
	}
	*o = 0;
	loglen[side] = (size_t) (o - logs[side]);
}

static uint32_t bits32 (float f)	{ uint32_t u; memcpy (&u, &f, sizeof (u)); return u; }
static uint64_t bits64 (double d)	{ uint64_t u; memcpy (&u, &d, sizeof (u)); return u; }

static uint64_t fnv (const void *p, size_t n)
{
	const byte	*b = p;
	uint64_t	h = 1469598103934665603ull;
	size_t		i;

	for (i = 0; i < n; i++)
		h = (h ^ b[i]) * 1099511628211ull;
	return h;
}

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_CALLS,
	O_SPEC_PW_FAIL, O_PW_FAIL, O_SPEC_PASS, O_PLAYER_PASS, O_SPEC_ZERO, O_PW_NONE_ANYCASE, O_PW_MATCH, O_PW_CASE,
	O_RECONNECT, O_RECONNECT_PROG, O_CMPADR_SAME_IP,
	O_CLAMP_MC, O_CLAMP_MS, O_CLAMP_SUM, O_CLAMP_BUG, O_INT_OVERFLOW,
	O_FULL_PLAYER, O_FULL_SPEC, O_MISCOUNTED, O_ACCEPT, O_ACCEPT_SPEC, O_ACCEPT_PLAYER,
	O_PROTO_SET, O_PROTO_A, O_PROTO_C, O_PROTO_PLAIN,
	O_HC_OFF, O_HC_FILTERED, O_HC_OFF_FULL, O_HC_ON_TRUNC, O_ARG_TRUNC, O_STAR_REFUSED,
	O_PARM_NAN, O_PROG_MUTATE, O_FATAL, O_DUP_NAME,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "calls",
	"spec_pw_fail", "pw_fail", "spec_pass", "player_pass", "spec_zero", "pw_none_anycase", "pw_match", "pw_case",
	"reconnect", "reconnect_prog", "cmpadr_same_ip",
	"clamp_mc", "clamp_ms", "clamp_sum", "clamp_bug", "int_overflow",
	"full_player", "full_spec", "miscounted", "accept", "accept_spec", "accept_player",
	"proto_set", "proto_A", "proto_c", "proto_plain",
	"hc_off", "hc_filtered", "hc_off_full", "hc_on_trunc", "arg_trunc", "star_refused",
	"parm_nan", "prog_mutate", "fatal", "dup_name",
};
static long	outcomes[O_NUM];
static const long minimum[O_NUM] = {
	[O_CASES] = CASES,
	[O_CALLS] = 420000,
	[O_SPEC_PW_FAIL] = 71000,
	[O_PW_FAIL] = 181000,
	[O_SPEC_PASS] = 50000,
	[O_PLAYER_PASS] = 121000,
	[O_SPEC_ZERO] = 34000,
	[O_PW_NONE_ANYCASE] = 65000,
	[O_PW_MATCH] = 8300,
	[O_PW_CASE] = 6500,
	[O_RECONNECT] = 132000,
	[O_RECONNECT_PROG] = 46000,
	[O_CMPADR_SAME_IP] = 44000,
	[O_CLAMP_MC] = 8900,
	[O_CLAMP_MS] = 17000,
	[O_CLAMP_SUM] = 51000,
	[O_CLAMP_BUG] = 32000,
	[O_INT_OVERFLOW] = 8500,
	[O_FULL_PLAYER] = 55000,
	[O_FULL_SPEC] = 13600,
	[O_MISCOUNTED] = 11700,
	[O_ACCEPT] = 90000,
	[O_ACCEPT_SPEC] = 34000,
	[O_ACCEPT_PLAYER] = 56000,
	[O_PROTO_SET] = 30000,
	[O_PROTO_A] = 13000,
	[O_PROTO_C] = 6400,
	[O_PROTO_PLAIN] = 41000,
	[O_HC_OFF] = 68000,
	[O_HC_FILTERED] = 47000,
	[O_HC_OFF_FULL] = 22000,
	[O_HC_ON_TRUNC] = 33000,
	[O_ARG_TRUNC] = 51000,
	[O_STAR_REFUSED] = 34000,
	[O_PARM_NAN] = 90000,
	[O_PROG_MUTATE] = 69000,
	[O_FATAL] = 260,
	[O_DUP_NAME] = 10700,
};

static void count (int o)
{
	if (side == PRIMARY)
		outcomes[o]++;
}

/* --- the case ----------------------------------------------------------------- */

typedef struct
{
	netadr_t	from;
	char		qport[32];
	char		info[ARGMAX];
	size_t		infolen;
} op_t;

typedef struct
{
	int		state, spectator, userid, old_frags, playerclass, siege_team, download;
	int		adr;
	double		started;
	float		last_received;
	char		name[32];
	char		userinfo[MAX_INFO_STRING];
	float		ping[UPDATE_BACKUP];
	int		msg_cursize, msg_overflowed;
	float		frags, level, health;
	int		puzzle;
} pclient_t;

static netadr_t	adr_pool[NADR];

static struct
{
	pclient_t	cl[MAX_CLIENTS];
	double		realtime, svtime;
	const char	*pw, *spw;
	int		highchars, protocol;
	int		mc, ms;
	int		dm, siege, spec_func, cd_func, snp_func, self0;
	float		timelimit, fraglimit;
	ptrdiff_t	edicts_shift;
	int		rel_cursize, rel_allow;
	/* PR_ExecuteProgram's stand-in for the progs, by call number */
	int		prog_act[8];
	int		prog_arg[8];
	uint32_t	parms[8][NPARMS];
} proto;

static op_t	ops[MAXOPS];
static int	nops;
static char	junk[520];	/* what Info_ValueForKey's buffers start each side holding */

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.%";
/* the passwords and the values offered for them: empty, "none" in three
 * cases, and others, some differing from another only in case */
static const char *const	pw_values[] = { "", "", "none", "NONE", "None", "fake-pass", "FAKE-pass", "fake-spec",
	"Fake-Spec", "x", "X", "0", "nonex" };
#define NPW	((int) (sizeof (pw_values) / sizeof (pw_values[0])))

static void rand_str (char *out, int n, const char *alphabet)
{
	int	i, m = (int) strlen (alphabet);

	for (i = 0; i < n; i++)
		out[i] = alphabet[irand (m)];
	out[n] = 0;
}

static void gen_client (pclient_t *c, int nonfree)
{
	int	k;

	memset (c, 0, sizeof (*c));
	if (!nonfree)
		c->state = cs_free;
	else
	{
		switch (irand (10))
		{
		case 0: case 1: c->state = cs_zombie; break;
		case 2: case 3: case 4: c->state = cs_connected; break;
		case 5: c->state = chance (50) ? 7 : -1; break;
		default: c->state = cs_spawned; break;
		}
	}
	c->spectator = chance (70) ? 0 : chance (70) ? 1 : 2 + irand (5);
	c->userid = (int) rnd () % 3000;
	c->old_frags = irand (200) - 20;
	c->playerclass = irand (7);
	c->siege_team = irand (3);
	c->download = chance (10) ? 1 + irand (NFILES - 1) : 0;
	c->adr = irand (NADR);
	c->last_received = (float) proto.realtime;
	c->started = proto.realtime - (double) irand (5000) / 10.0;
	/* names the new client's may collide with; never empty and never with
	 * a `"', which SV_ExtractFromUserinfo would loop on forever (slice H1) */
	switch (irand (6))
	{
	case 0: strcpy (c->name, "player"); break;
	case 1: strcpy (c->name, "unnamed"); break;
	case 2: strcpy (c->name, "(1)player"); break;
	default: rand_str (c->name, 1 + irand (30), printable); if (c->name[0] == ' ') c->name[0] = 'n'; break;
	}
	snprintf (c->userinfo, sizeof (c->userinfo), "\\name\\%s\\topcolor\\%d", c->name, irand (14));
	for (k = 0; k < UPDATE_BACKUP; k++)
		c->ping[k] = chance (60) ? (float) irand (400) / 1000.0f : 0.0f;
	switch (irand (8))
	{
	case 0: c->msg_cursize = HWNET_MAX_MSGLEN; break;	/* the disconnect overflows */
	default: c->msg_cursize = irand (400); break;
	}
	c->msg_overflowed = chance (5);
	c->frags = (float) (irand (100) - 10);
	c->level = (float) irand (40);
	c->health = chance (70) ? 1.0f : 0.0f;
	c->puzzle = chance (50) ? 0 : irand (12) - 2;
}

static int gen_limit (void)
{
	switch (irand (20))
	{
	case 0: return 32 + 1 + irand (100);		/* clamped */
	case 1: return -1 - irand (5);
	case 2: return 0;
	case 3: return chance (50) ? INT_MAX : INT_MAX - irand (40);
	case 4: return chance (50) ? INT_MIN : INT_MIN + irand (40);
	case 5: case 6: return 32;
	case 7: case 8: case 9: return irand (33);
	default: return 4 + irand (13);
	}
}

static uint32_t gen_parm (void)
{
	float	f;

	switch (irand (10))
	{
	case 0: return 0x7fa00000u | (rnd () & 0x1fffff);	/* signalling NaN */
	case 1: return 0x7fc00000u | (rnd () & 0x3fffff);	/* quiet NaN */
	case 2: return 0xffffffffu;
	case 3: return 0x7f800000u;				/* infinity */
	case 4: return (uint32_t) irand (5000);			/* a string_t, or a denormal */
	case 5: return rnd () ^ (rnd () << 16);
	default: f = (float) (irand (2000) - 1000) / 4.0f; return bits32 (f);
	}
}

static void gen_state (void)
{
	int	k, j, nonfree;

	memset (&proto, 0, sizeof (proto));
	proto.realtime = 10.0 + (double) irand (200000) + (double) irand (1000) / 1000.0;
	/* how many slots are taken: none to all, most often a few */
	switch (irand (6))
	{
	case 0: nonfree = MAX_CLIENTS; break;
	case 1: nonfree = MAX_CLIENTS - 1 - irand (3); break;
	case 2: nonfree = irand (MAX_CLIENTS + 1); break;
	default: nonfree = irand (12); break;
	}
	for (k = 0; k < MAX_CLIENTS; k++)
		gen_client (&proto.cl[k], 0);
	/* take nonfree slots, at random places */
	for (j = 0; j < nonfree; j++)
	{
		do
			k = irand (MAX_CLIENTS);
		while (proto.cl[k].state != cs_free && nonfree < MAX_CLIENTS);
		gen_client (&proto.cl[k], 1);
		if (nonfree == MAX_CLIENTS)
			for (k = 0; k < MAX_CLIENTS; k++)
				if (proto.cl[k].state == cs_free)
					gen_client (&proto.cl[k], 1);
	}
	proto.svtime = (double) irand (10000);
	proto.pw = pw_values[irand (NPW)];
	proto.spw = pw_values[irand (NPW)];
	proto.highchars = chance (40) ? 0 : chance (85) ? 1 : 2 + irand (5);
	switch (irand (12))
	{
	case 0: proto.protocol = PROTOCOL_VERSION; break;
	case 1: proto.protocol = PROTOCOL_VERSION_EXT; break;
	case 2: proto.protocol = PROTOCOL_VERSION_HEXENWAIL_1; break;
	case 3: proto.protocol = chance (50) ? -3 : 12345; break;
	default: proto.protocol = 0; break;
	}
	proto.mc = gen_limit ();
	proto.ms = gen_limit ();
	proto.dm = chance (30) ? DM_SIEGE : irand (5);
	proto.siege = chance (70);
	proto.spec_func = chance (50) ? 0 : 1 + irand (400);
	proto.cd_func = irand (400);
	proto.snp_func = irand (400);
	proto.self0 = (int) rnd ();
	proto.timelimit = (float) irand (60);
	proto.fraglimit = (float) irand (60);
	proto.edicts_shift = chance (10) ? (ptrdiff_t) sizeof (edict_t) : 0;
	proto.rel_allow = chance (95);
	proto.rel_cursize = proto.rel_allow ? irand (MAX_MSGLEN) : (chance (70) ? irand (500) : MAX_MSGLEN - irand (200));
	/* "\k\" and 511 bytes, a `(' or `)' often at 2 and 3 */
	memcpy (junk, "\\k\\", 3);
	rand_str (junk + 3, 511, "()()))((ab ZZ09");
	for (k = 0; k < 8; k++)
	{
		proto.prog_act[k] = chance (50) ? 0 : 1 + irand (5);
		proto.prog_arg[k] = irand (MAX_CLIENTS);
		for (j = 0; j < NPARMS; j++)
			proto.parms[k][j] = gen_parm ();
	}
}

/* --- the userinfo token ----------------------------------------------------- */

static char	*put_ptr, *put_end;

static void put (const char *s)
{
	while (*s && put_ptr < put_end)
		*put_ptr++ = *s++;
}

static void put_odd_chars (int n)
{
	static const byte	odd[] = { 1, 9, 10, 27, 31, 127, 128, 160, 200, 255 };

	while (n-- > 0 && put_ptr < put_end)
		*put_ptr++ = (char) odd[irand ((int) sizeof (odd))];
}

static void put_value (const char *v)
{
	put (v);
	if (proto.highchars == 0 ? chance (30) : chance (8))
		put_odd_chars (1 + irand (4));
}

static void put_pair (const char *k, const char *v)
{
	put ("\\");
	put (k);
	put ("\\");
	put_value (v);
}

static void gen_info (op_t *op)
{
	static const char *const	caps[] = { "c", "A", "Ac", "cA", "zz", "a", "C", "xAx", "", "cc" };
	char	value[64];
	int	order[8], k, j, t, n;

	put_ptr = op->info;
	put_end = op->info + sizeof (op->info) - 1;

	if (chance (5))
		put ("junk");				/* no leading backslash */
	for (k = 0; k < 8; k++)
		order[k] = k;
	for (k = 7; k > 0; k--)
	{
		j = irand (k + 1);
		t = order[k]; order[k] = order[j]; order[j] = t;
	}
	for (k = 0; k < 8; k++)
	{
		switch (order[k])
		{
		case 0:	/* name */
			if (chance (85))
			{
				int	c = irand (MAX_CLIENTS);

				switch (irand (7))
				{
				case 0: put_pair ("name", proto.cl[c].name); break;	/* a duplicate, if spawned */
				case 1: put_pair ("name", "console"); break;
				case 2: put_pair ("name", "  padded  "); break;
				case 3: put_pair ("name", ""); break;
				default: rand_str (value, 1 + irand (20), printable); put_pair ("name", value); break;
				}
			}
			break;
		case 1:	/* spectator */
			if (chance (45))
				put_pair ("spectator", chance (40) ? (chance (50) ? "1" : "0") : pw_values[irand (NPW)]);
			break;
		case 2:	/* password */
			if (chance (50))
				put_pair ("password", pw_values[irand (NPW)]);
			break;
		case 3:	/* *cap */
			if (chance (60))
				put_pair ("*cap", caps[irand ((int) (sizeof (caps) / sizeof (caps[0])))]);
			break;
		case 4:	/* already a spectator star key */
			if (chance (10))
				put_pair ("*spectator", chance (50) ? "1" : "0");
			break;
		case 5:	/* what SV_ExtractFromUserinfo reads */
			if (chance (40))
			{
				snprintf (value, sizeof (value), "%d", irand (12000));
				put_pair ("rate", value);
			}
			if (chance (40))
			{
				snprintf (value, sizeof (value), "%d", irand (8) - 1);
				put_pair ("playerclass", value);
			}
			if (chance (20))
				put_pair ("msg", "2");
			break;
		case 6:	/* padding, so the token runs from short to past 1024
			 * bytes, in values of at most 400: one of 512 or more
			 * would overflow Info_ValueForKey's buffers (see main) */
			n = chance (60) ? irand (40) : chance (50) ? 100 + irand (120) : 800 + irand (400);
			for (t = 0; n > 0 && put_ptr < put_end; t++)
			{
				snprintf (value, sizeof (value), "\\pad%d\\", t);
				put (value);
				for (j = 0; j < 400 && n > 0 && put_ptr < put_end; j++, n--)
					*put_ptr++ = 'p';
			}
			break;
		default:
			if (chance (30))
				put_pair ("topcolor", "4");
			if (chance (10))
				put_odd_chars (1 + irand (6));
			break;
		}
	}
	if (chance (5))
		put ("\\");				/* a key with no value */
	*put_ptr = 0;
	op->infolen = (size_t) (put_ptr - op->info);
}

static void gen_ops (void)
{
	int	k;

	nops = 1 + irand (MAXOPS);
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];

		memset (op, 0, sizeof (*op));
		op->from = adr_pool[irand (NADR)];
		switch (irand (6))
		{
		case 0: strcpy (op->qport, ""); break;
		case 1: strcpy (op->qport, "abc"); break;
		case 2: snprintf (op->qport, sizeof (op->qport), "%d", -irand (100)); break;
		case 3: strcpy (op->qport, "99999999999"); break;
		default: snprintf (op->qport, sizeof (op->qport), "%d", irand (65536)); break;
		}
		gen_info (op);
	}
}

/* --- the engine functions the port and the C call ----------------------------- */

static jmp_buf	fatal_jmp;
static int	fatal_armed;
static const op_t	*cur_op;
static int	prog_calls, last_cleared, new_slot;

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	if (++con_lines > CON_CAP)
	{
		fprintf (stderr, "harness bug: more than %d console lines in one case\n", CON_CAP);
		abort ();
	}
	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
	if (!strcmp (fmt, "%s:reconnect\n"))
		count (O_RECONNECT);
	else if (!strcmp (fmt, "WARNING: miscounted available clients\n"))
		count (O_MISCOUNTED);
	else if (!strcmp (fmt, "%s:spectator password failed\n"))
		count (O_SPEC_PW_FAIL);
	else if (!strcmp (fmt, "%s:password failed\n"))
		count (O_PW_FAIL);
	else if (strstr (fmt, "Info string length exceeded"))
		count (O_STAR_REFUSED);
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;

	logf_ ("SYS_ERROR: ");
	va_start (ap, error);
	logv (error, ap);
	va_end (ap);
	logf_ ("|\n");
	if (!fatal_armed)
		abort ();
	count (O_FATAL);
	longjmp (fatal_jmp, 1);
}

/* armed only for the client_temp guard check (temp_guard_stops) */
static jmp_buf	sv_error_jmp;
static int	sv_error_armed;
static char	sv_error_msg[160];

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	va_list	ap;

	if (!sv_error_armed)
	{
		fprintf (stderr, "harness bug: SV_Error (%s)\n", error);
		abort ();
	}
	va_start (ap, error);
	vsnprintf (sv_error_msg, sizeof (sv_error_msg), error, ap);
	va_end (ap);
	longjmp (sv_error_jmp, 1);
}

/* 1 if the Rust's client_temp stops in SV_Error for a client_t of size
 * bytes, 0 if it returns its buffer, -1 if it returns anything else */
static int temp_guard_stops (size_t size)
{
	void *volatile	buf = NULL;

	sv_error_msg[0] = 0;
	sv_error_armed = 1;
	if (setjmp (sv_error_jmp))
	{
		sv_error_armed = 0;
		return 1;
	}
	buf = SvMainHw_TestClientTemp (size);
	sv_error_armed = 0;
	return buf == SvMainHw_TestClientTemp (sizeof (client_t)) ? 0 : -1;
}

/* sizebuf.rs's SZ_Init allocates when given no buffer; both calls give one */
void *Hunk_AllocName (int size, const char *name)
{
	fprintf (stderr, "harness bug: Hunk_AllocName (%d, %s)\n", size, name);
	abort ();
}

/* info_str.rs reads sv_highchars through the cvar table */
cvar_t *Cvar_FindVar (const char *var_name)
{
	if (!strcmp (var_name, "sv_highchars"))
		return &sv_highchars;
	fprintf (stderr, "harness bug: Cvar_FindVar (%s)\n", var_name);
	abort ();
}

/* common.c's, as the engine compiles it */
int q_strcasecmp (const char * s1, const char * s2)
{
	const char * p1 = s1;
	const char * p2 = s2;
	char c1, c2;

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

const char *Cmd_Argv (int arg)
{
	logf_ ("ARGV %d\n", arg);
	if (arg == 1)
		return cur_op->qport;
	if (arg == 2)
		return cur_op->info;
	return arg == 0 ? "connect" : "";
}

static int adr_index (const netadr_t *a)
{
	int	k;

	for (k = 0; k < NADR; k++)
		if (!memcmp (a, &adr_pool[k], sizeof (*a)))
			return k;
	return -1;
}

static void log_adr (const netadr_t *a)
{
	logf_ ("%s %u.%u.%u.%u:%u/%u", a == &net_from ? "net_from" : "copy",
		a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port, a->pad);
}

/* the slot a pointer into svs.clients lies in, or -1 */
static int slot_of (const void *p, size_t member)
{
	const byte	*b = (const byte *) p - member;
	ptrdiff_t	d = b - (const byte *) svs.clients;

	if (d < 0 || d % (ptrdiff_t) sizeof (client_t) || d / (ptrdiff_t) sizeof (client_t) >= MAX_CLIENTS)
		return -1;
	return (int) (d / (ptrdiff_t) sizeof (client_t));
}

static char	adr_buf[64];

const char *NET_AdrToString (const netadr_t *a)
{
	logf_ ("ADRTOSTRING ");
	log_adr (a);
	logf_ ("\n");
	snprintf (adr_buf, sizeof (adr_buf), "%u.%u.%u.%u:%u", a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	return adr_buf;
}

qboolean NET_CompareAdr (const netadr_t *a, const netadr_t *b)
{
	qboolean	same = a->ip[0] == b->ip[0] && a->ip[1] == b->ip[1] && a->ip[2] == b->ip[2]
				&& a->ip[3] == b->ip[3] && a->port == b->port;

	logf_ ("CMPADR ");
	log_adr (a);
	logf_ (" with client %d's -> %d\n", slot_of (b, offsetof (client_t, netchan.remote_address)), same);
	if (!same && !memcmp (a->ip, b->ip, 4))
		count (O_CMPADR_SAME_IP);
	return same;
}

#ifdef GENERATE
void Netchan_OutOfBandPrint (const netadr_t *adr, const char *format, ...)
{
	static char	text[1024];
	va_list		ap;
	int		n;

	va_start (ap, format);
	n = vsnprintf (text, sizeof (text), format, ap);
	va_end (ap);
#else
void Netchan_OutOfBand (const netadr_t *adr, int n, byte *data)
{
    const char *text = (const char *)data;
#endif
	logf_ ("OOBPRINT ");
	log_adr (adr);
	logf_ (" %d \"", n);
	log_bytes (text, n > 0 ? (size_t) n : 0);
	logf_ ("\"\n");
	if (n == (int)sizeof("\nserver is full\n\n") && !memcmp(text + 1, "\nserver is full\n\n", n - 1))
		count (new_slot == -2 ? O_FULL_SPEC : O_FULL_PLAYER);
}

/* net_chan.rs's HWNetchan_Setup */
void Netchan_Setup (netchan_t *chan, const netadr_t *adr)
{
	logf_ ("NETCHAN_SETUP client %d ", slot_of (chan, offsetof (client_t, netchan)));
	log_adr (adr);
	logf_ ("\n");
	memset (chan, 0, sizeof (*chan));
	chan->remote_address = *adr;
	chan->last_received = realtime;
	SZ_Init (&chan->message, chan->message_buf, sizeof (chan->message_buf));
	chan->message.allowoverflow = true;
	chan->rate = 1.0 / 2500;
}

/* cvar.c's: the value, and the integer from it; the string is not read */
void Cvar_SetValueQuick (cvar_t *var, const float value)
{
	logf_ ("CVAR_SETVALUE %s %08x\n", var->name, bits32 (value));
	var->value = value;
	var->integer = (int) value;
}

edict_t *EDICT_NUM (int n)
{
	logf_ ("EDICT_NUM %d\n", n);
	if (n < 0 || n > MAX_CLIENTS)
	{
		fprintf (stderr, "harness bug: EDICT_NUM (%d)\n", n);
		abort ();
	}
	return &edicts[n];
}

/* pr_edict.c's */
void ED_ClearEdict (edict_t *e)
{
	int	n = (int) (e - edicts);

	logf_ ("ED_CLEAREDICT %d\n", n);
	memset (&e->v, 0, sizeof (e->v));
	e->free = false;
	last_cleared = n;
}

const char *PR_GetString (int num)
{
	logf_ ("GETSTRING %d\n", num);
	return (num % 3 == 0) ? "" : "puzzle piece";
}

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	int		call = prog_calls++ & 7;
	int		act = proto.prog_act[call], arg = proto.prog_arg[call];
	int		k;
	client_t	*cl;

	logf_ ("PROG %d \"%s\" self %d\n", fnum, funcname, *sv_globals.self);
	if (!strcmp (funcname, "SetNewParms"))
	{
		memcpy (sv_globals.parm, proto.parms[call], sizeof (proto.parms[call]));
		for (k = 0; k < NUM_SPAWN_PARMS; k++)
			if (isnan (sv_globals.parm[k]))
			{
				count (O_PARM_NAN);
				break;
			}
		if (!act || last_cleared < 1)
			return;
		count (O_PROG_MUTATE);
		cl = &svs.clients[last_cleared - 1];
		switch (act)
		{
		case 1:	/* the parms the C reads are elsewhere now */
			sv_globals.parm = (float *) (sv_globals.parm == (float *) parm_store[0] ? parm_store[1] : parm_store[0]);
			memcpy (sv_globals.parm, proto.parms[(call + 1) & 7], sizeof (proto.parms[0]));
			break;
		case 2: cl->spectator = !cl->spectator; break;
		case 3: q_strlcpy (cl->name, "renamed by progs", sizeof (cl->name)); break;
		default: break;
		}
		return;
	}
	/* a disconnect function, from SV_DropClient on a reconnect */
	count (O_RECONNECT_PROG);
	if (!act)
		return;
	count (O_PROG_MUTATE);
	switch (act)
	{
	case 1:	/* a client leaves: one more slot, one fewer counted */
		for (k = 0; k < MAX_CLIENTS; k++)
			if (svs.clients[(arg + k) % MAX_CLIENTS].state != cs_free)
			{
				svs.clients[(arg + k) % MAX_CLIENTS].state = cs_free;
				break;
			}
		break;
	case 2:	/* the first free slot is taken */
		for (k = 0; k < MAX_CLIENTS; k++)
			if (svs.clients[k].state == cs_free)
			{
				svs.clients[k].state = cs_connected;
				break;
			}
		break;
	case 3:
		svs.clients[arg].spectator = !svs.clients[arg].spectator;
		break;
	case 4:	/* cvar_set maxclients and maxspectators */
		maxclients.integer = arg;
		maxclients.value = (float) arg;
		maxspectators.integer = 40 - arg;
		maxspectators.value = (float) (40 - arg);
		break;
	default:
		break;
	}
}

int __wrap_fclose (FILE *f)
{
	long	*p = (long *) f;

	if (p >= fake_files && p < fake_files + NFILES)
		logf_ ("FCLOSE file %d\n", (int) (p - fake_files));
	else
		logf_ ("FCLOSE other\n");
	return 0;
}

/* --- one side ------------------------------------------------------------------ */

static int	dirty[MAX_CLIENTS], ndirty;
static int	last_cursize[MAX_CLIENTS];

static void seed_cvar (cvar_t *v, int integer)
{
	v->integer = integer;
	v->value = (float) integer;
}

static void seed (void)
{
	int	k, j;

	/* every slot a call filled goes back to the pattern */
	for (j = 0; j < ndirty; j++)
		memset (&svs.clients[dirty[j]], PATTERN, sizeof (client_t));
	ndirty = 0;
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		client_t	*cl = &svs.clients[k];
		pclient_t	*p = &proto.cl[k];
		edict_t		*e = &edicts[k + 1];

		cl->state = p->state;
		cl->spectator = p->spectator;
		cl->userid = p->userid;
		cl->old_frags = p->old_frags;
		cl->playerclass = p->playerclass;
		cl->siege_team = p->siege_team;
		cl->download = p->download ? (FILE *) &fake_files[p->download] : NULL;
		cl->connection_started = p->started;
		cl->netchan.last_received = p->last_received;
		cl->netchan.remote_address = adr_pool[p->adr];
		memcpy (cl->name, p->name, sizeof (cl->name));
		memcpy (cl->userinfo, p->userinfo, sizeof (cl->userinfo));
		for (j = 0; j < UPDATE_BACKUP; j++)
			cl->frames[j].ping_time = p->ping[j];
		memset (&cl->netchan.message, 0, sizeof (cl->netchan.message));
		cl->netchan.message.allowoverflow = true;
		cl->netchan.message.data = cl->netchan.message_buf;
		cl->netchan.message.maxsize = HWNET_MAX_MSGLEN;
		cl->netchan.message.cursize = p->msg_cursize;
		cl->netchan.message.overflowed = p->msg_overflowed;
		/* a drop writes one byte, from the seeded cursize on or from 0
		 * after an overflow clears the channel, at most MAXOPS a case:
		 * where the last side's seed put them, and where this one's will */
		for (j = 0; j < MAXOPS; j++)
		{
			cl->netchan.message_buf[j] = PATTERN;
			if (last_cursize[k] + j < (int) sizeof (cl->netchan.message_buf))
				cl->netchan.message_buf[last_cursize[k] + j] = PATTERN;
			if (p->msg_cursize + j < (int) sizeof (cl->netchan.message_buf))
				cl->netchan.message_buf[p->msg_cursize + j] = PATTERN;
		}
		last_cursize[k] = p->msg_cursize;
		cl->edict = e;
		memset (e, 0, sizeof (*e));
		e->v.frags = p->frags;
		e->v.level = p->level;
		e->v.puzzle_inv1 = p->puzzle;
		e->v.health = p->health;
	}
	memset (&edicts[0], 0, sizeof (edicts[0]));
	sv.edicts = (edict_t *) ((byte *) edicts + proto.edicts_shift);
	sv.time = proto.svtime;
	memset (&sv.reliable_datagram, 0, sizeof (sv.reliable_datagram));
	sv.reliable_datagram.data = sv.reliable_datagram_buf;
	sv.reliable_datagram.maxsize = sizeof (sv.reliable_datagram_buf);
	sv.reliable_datagram.cursize = proto.rel_cursize;
	sv.reliable_datagram.allowoverflow = proto.rel_allow;
	memset (sv.reliable_datagram_buf, 0x5a, sizeof (sv.reliable_datagram_buf));
	g_self = proto.self0;
	g_clientdisconnect = proto.cd_func;
	g_setnewparms = proto.snp_func;
	sv_globals.self = &g_self;
	sv_globals.ClientDisconnect = &g_clientdisconnect;
	sv_globals.SetNewParms = &g_setnewparms;
	sv_globals.defLosses = proto.siege ? &def_losses : NULL;
	sv_globals.attLosses = &att_losses;
	memset (parm_store, 0x3c, sizeof (parm_store));
	sv_globals.parm = (float *) parm_store[0];
	def_losses = 3.0f;
	att_losses = 4.0f;
	SpectatorDisconnect = proto.spec_func;
	dmMode.integer = proto.dm;
	timelimit.value = proto.timelimit;
	fraglimit.value = proto.fraglimit;
	realtime = proto.realtime;
	sv_protocol = proto.protocol;
	seed_cvar (&sv_highchars, proto.highchars);
	seed_cvar (&maxclients, proto.mc);
	seed_cvar (&maxspectators, proto.ms);
	password.string = (char *) proto.pw;
	password.flags = 0;
	spectator_password.string = (char *) proto.spw;
	spectator_password.flags = 0;
}

/* what one client is, for the per-call report */
static void log_client (int k)
{
	client_t	*cl = &svs.clients[k];
	long		*dl = (long *) cl->download;

	logf_ ("  client %d: state %d spec %d userid %d name \"%s\" info %016llx dl %d msg %d/%d/%d %016llx recv %08x started %016llx frags %d\n",
		k, cl->state, cl->spectator, cl->userid, cl->name,
		(unsigned long long) fnv (cl->userinfo, sizeof (cl->userinfo)),
		dl == NULL ? -1 : (dl >= fake_files && dl < fake_files + NFILES) ? (int) (dl - fake_files) : 99,
		cl->netchan.message.cursize, cl->netchan.message.overflowed, cl->netchan.message.allowoverflow,
		(unsigned long long) fnv (cl->netchan.message_buf, cl->netchan.message.cursize > 0 ? (size_t) cl->netchan.message.cursize : 0),
		bits32 (cl->netchan.last_received), (unsigned long long) bits64 (cl->connection_started),
		cl->old_frags);
}

static int client_seeded (int k)
{
	client_t	*cl = &svs.clients[k];
	pclient_t	*p = &proto.cl[k];

	return cl->state == p->state && cl->spectator == p->spectator && cl->old_frags == p->old_frags
		&& cl->userid == p->userid
		&& cl->download == (p->download ? (FILE *) &fake_files[p->download] : NULL)
		&& bits64 (cl->connection_started) == bits64 (p->started)
		&& bits32 (cl->netchan.last_received) == bits32 (p->last_received)
		&& !memcmp (&cl->netchan.remote_address, &adr_pool[p->adr], sizeof (netadr_t))
		&& !memcmp (cl->name, p->name, sizeof (cl->name))
		&& !memcmp (cl->userinfo, p->userinfo, sizeof (cl->userinfo))
		&& cl->netchan.message.cursize == p->msg_cursize
		&& cl->netchan.message.overflowed == p->msg_overflowed
		&& cl->netchan.message.data == cl->netchan.message_buf
		&& cl->edict == &edicts[k + 1];
}

static void report (void)
{
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
		if (!client_seeded (k))
			log_client (k);
	for (k = 0; k <= MAX_CLIENTS; k++)
		if (bits32 (edicts[k].v.frags) != bits32 (k ? proto.cl[k - 1].frags : 0.0f)
		 || edicts[k].v.puzzle_inv1 != (k ? proto.cl[k - 1].puzzle : 0))
			logf_ ("  edict %d: frags %08x puzzle %d\n", k, bits32 (edicts[k].v.frags), edicts[k].v.puzzle_inv1);
	logf_ ("  reliable %d/%d/%d %016llx self %d parm %s\n", sv.reliable_datagram.cursize,
		sv.reliable_datagram.overflowed, sv.reliable_datagram.allowoverflow,
		(unsigned long long) fnv (sv.reliable_datagram_buf, (size_t) sv.reliable_datagram.cursize), *sv_globals.self,
		sv_globals.parm == (float *) parm_store[0] ? "0" : "1");
	logf_ ("  cvars sv_highchars %d %08x maxclients %d %08x maxspectators %d %08x password \"%s\" %u spectator_password \"%s\" %u protocol %d\n",
		sv_highchars.integer, bits32 (sv_highchars.value),
		maxclients.integer, bits32 (maxclients.value), maxspectators.integer, bits32 (maxspectators.value),
		password.string, password.flags, spectator_password.string, spectator_password.flags, sv_protocol);
}

/* classify the primary call before it runs, from the state it will read */
static void classify (const op_t *op)
{
	char		ui[1024], name[512];
	const char	*s;
	int		spectator, k, nclients = 0, nspec = 0, mc, ms, n;

	count (O_CALLS);
	if (op->infolen > 1023)
		count (O_ARG_TRUNC);
	q_strlcpy (ui, op->info, sizeof (ui));
	s = Info_ValueForKey (ui, "spectator");
	spectator = s[0] && strcmp (s, "0");
	if (s[0] && !strcmp (s, "0"))
		count (O_SPEC_ZERO);
	if (!spectator)
		s = Info_ValueForKey (ui, "password");
	{
		const char	*pw = spectator ? spectator_password.string : password.string;

		if (pw[0] && !q_strcasecmp (pw, "none") && strcmp (pw, "none"))
			count (O_PW_NONE_ANYCASE);
		if (pw[0] && q_strcasecmp (pw, "none") && !strcmp (pw, s))
			count (O_PW_MATCH);
		if (pw[0] && q_strcasecmp (pw, "none") && strcmp (pw, s) && !q_strcasecmp (pw, s))
			count (O_PW_CASE);
		if (pw[0] && q_strcasecmp (pw, "none") && strcmp (pw, s))
			return;
	}
	count (spectator ? O_SPEC_PASS : O_PLAYER_PASS);
	new_slot = spectator ? -2 : -1;
	if (!sv_highchars.integer)
	{
		count (O_HC_OFF);
		for (k = 0, n = 0; ui[k]; k++)
			if ((byte) ui[k] > 31 && (byte) ui[k] <= 127)
				n++;
		if (n != k)
			count (O_HC_FILTERED);
		if (n >= MAX_INFO_STRING - 1)
			count (O_HC_OFF_FULL);
	}
	else if (strlen (ui) >= MAX_INFO_STRING)
		count (O_HC_ON_TRUNC);
	q_strlcpy (name, Info_ValueForKey (ui, "name"), sizeof (name));
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		if (svs.clients[k].state == cs_free)
			continue;
		if (svs.clients[k].state == cs_spawned && !q_strcasecmp (svs.clients[k].name, name))
			count (O_DUP_NAME);
		if (svs.clients[k].spectator)
			nspec++;
		else
			nclients++;
	}
	mc = maxclients.integer;
	ms = maxspectators.integer;
	if (mc > MAX_CLIENTS)
		count (O_CLAMP_MC), mc = MAX_CLIENTS;
	if (ms > MAX_CLIENTS)
		count (O_CLAMP_MS), ms = MAX_CLIENTS;
	if ((long) ms + mc > INT_MAX || (long) ms + mc < INT_MIN
	 || (long) MAX_CLIENTS - ms + mc > INT_MAX || (long) MAX_CLIENTS - ms + mc < INT_MIN)
		count (O_INT_OVERFLOW);
	if ((int) ((unsigned) ms + (unsigned) mc) > MAX_CLIENTS)
	{
		count (O_CLAMP_SUM);
		if (ms != mc)
			count (O_CLAMP_BUG);	/* 32 - ms + mc is not 32 - mc */
	}
	(void) nclients; (void) nspec;
}

/* after the primary call: what it did */
static void classify_after (int slot)
{
	client_t	*cl;

	if (slot < 0)
		return;
	cl = &svs.clients[slot];
	count (O_ACCEPT);
	count (cl->spectator ? O_ACCEPT_SPEC : O_ACCEPT_PLAYER);
	if (sv_protocol)
		count (O_PROTO_SET);
	else if (cl->protocol == PROTOCOL_VERSION_HEXENWAIL_1)
		count (O_PROTO_A);
	else if (cl->protocol == PROTOCOL_VERSION_EXT)
		count (O_PROTO_C);
	else
		count (O_PROTO_PLAIN);
}

#ifdef GENERATE
static byte	slot_saved[MAXOPS][sizeof (client_t)];
static int	slot_saved_k[MAXOPS];
static int slot_differs;
#endif

/* Info_ValueForKey's four rotating buffers: SV_ExtractFromUserinfo reads
 * bytes a shorter value left behind in them (slice H1), so each side starts
 * with all four holding the same 511 bytes of this case's junk.  Four calls
 * fill all four, wherever the rotation stands; with the four alike, where
 * it stands is not observable. */
static void reset_info_buffers (void)
{
	int	k;

	for (k = 0; k < 4; k++)
		Info_ValueForKey (junk, "k");
}

static void run_side (int s)
{
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	prog_calls = 0;
	con_lines = 0;
#ifdef GENERATE
	slot_differs = 0;
#endif
	seed ();
	reset_info_buffers ();

	fatal_armed = 1;
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];
		int	slot;

		net_from = op->from;
		cur_op = op;
		last_cleared = -1;
		new_slot = -1;
		if (setjmp (fatal_jmp))
		{
			logf_ ("-- the case ends: fatal\n");
			break;
		}
		logf_ ("-- SVC_DirectConnect from %d qport \"%s\" info %zu \"", adr_index (&op->from), op->qport, op->infolen);
		log_bytes (op->info, op->infolen);
		logf_ ("\"\n");
		classify (op);
		side_fn[s] ();
		/* the slot it filled, if any: ED_ClearEdict's edict names it */
		slot = last_cleared >= 1 ? last_cleared - 1 : -1;
		logf_ ("  filled %d\n", slot);
		if (slot >= 0)
		{
			dirty[ndirty++] = slot;
			if (s == PRIMARY)
				record_client (slot);
#ifdef GENERATE
			if (s == PRIMARY)
			{
				memcpy (slot_saved[k], &svs.clients[slot], sizeof (client_t));
				slot_saved_k[k] = slot;
			}
			else if (slot != slot_saved_k[k] || memcmp (slot_saved[k], &svs.clients[slot], sizeof (client_t)))
				slot_differs = 1;
#endif
		}
#ifdef GENERATE
		else if (s == PRIMARY)
			slot_saved_k[k] = -1;
		else if (slot_saved_k[k] != -1)
			slot_differs = 1;
#endif
		if (s == PRIMARY)
			classify_after (slot);
		report ();
	}
	fatal_armed = 0;
	net_from = (netadr_t) { { 0 }, 0, 0 };
	cur_op = NULL;
}

#ifdef GENERATE
static int same_log (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

#endif

static int cvar_is (const cvar_t *a, const char *name, const char *string)
{
	return !strcmp (a->name, name) && !strcmp (a->string, string) && a->flags == CVAR_NONE
		&& a->value == 0.0f && a->integer == 0 && !a->callback && !a->next && !a->default_string;
}

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
extern int SVC_TryDirectConnect (void);

int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	PR_ExecuteProgram (fnum, name);
	return fault_at (name, loglen[side]);
}

static void check_failures (void)
{
	static const char *const faults[] = { "SetNewParms", "ClientDisconnect", "SpectatorDisconnect" };
	op_t op = { .qport = "1", .info = "\\name\\joining" };
	memset (&proto, 0, sizeof proto);
	proto.pw = proto.spw = "";
	proto.mc = proto.ms = 4;
	proto.snp_func = 31;
	proto.parms[0][0] = 0x3f800000;
	proto.cd_func = 32;
	proto.spec_func = 33;
	side = PRIMARY;
	for (int i = 0; i < 3; i++) {
		loglen[side] = prog_calls = con_lines = 0;
		proto.cl[0].state = i ? cs_spawned : cs_free;
		proto.cl[0].spectator = i == 2;
		seed ();
		reset_info_buffers ();
		net_from = op.from = adr_pool[0];
		cur_op = &op;
		last_cleared = new_slot = -1;
		fault_target = faults[i];
		int status = SVC_TryDirectConnect ();
		if (status != 1 || prog_calls != 1 || (i && (last_cleared != -1 || svs.clients[0].state != cs_spawned))
		    || (!i && (last_cleared != 1 || svs.clients[0].spawn_parms[0] != 0)))
			abort ();
		check_cancelled (status, loglen[side]);
	}
	cur_op = NULL;
}
#endif

#ifndef GENERATE
static void properties (void)
{
	static const char *const caps[] = { "-", "a", "C", "c", "A", "Ac", "cxA" };
	op_t op = { .qport = "7" };

	proto.pw = proto.spw = "";
	proto.mc = proto.ms = 4;
	proto.snp_func = 31;
	for (int i = 0; i < 7; i++)
	for (int forced = 0; forced < 2; forced++)
	for (int spec = 0; spec < 2; spec++)
	{
		proto.protocol = forced ? 42 : 0;
		snprintf (op.info, sizeof op.info, "\\name\\alice\\*cap\\%s\\spectator\\%d", caps[i], spec);
		loglen[PRIMARY] = prog_calls = con_lines = 0;
		seed ();
		reset_info_buffers ();
		net_from = op.from = adr_pool[0];
		cur_op = &op;
		last_cleared = new_slot = -1;
#ifdef VM_CALLBACKS
		if (SVC_TryDirectConnect () != 0)
			abort ();
#else
		SVC_DirectConnect ();
#endif
		printf ("%s %d %d %d %d %d %d\n", caps[i], forced, spec, last_cleared,
			svs.clients[0].protocol, svs.clients[0].spectator, svs.clients[0].userid);
		dirty[ndirty++] = 0;
	}
	cur_op = NULL;
}
#endif

int main (int argc, char **argv)
{
	long	ncases = CASES, i;
#ifdef GENERATE
	long	fm = 0;
#endif
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;

	if (h->client_netchan != offsetof (client_t, netchan)
	 || h->client_netchan_remote_address != offsetof (client_t, netchan.remote_address)
	 || h->client_protocol != offsetof (client_t, protocol)
	 || h->client_datagram != offsetof (client_t, datagram)
	 || h->client_datagram_buf != offsetof (client_t, datagram_buf)
	 || h->datagram_buf_size != sizeof (svs.clients[0].datagram_buf)
	 || h->client_whensaid != offsetof (client_t, whensaid)
	 || h->client_whensaidhead != offsetof (client_t, whensaidhead)
	 || h->client_lockedtill != offsetof (client_t, lockedtill)
	 || h->client_spawn_parms != offsetof (client_t, spawn_parms)
	 || h->netadr_size != sizeof (netadr_t)
	 || h->client_size != sizeof (client_t)
	 || h->client_userinfo != offsetof (client_t, userinfo) || h->userinfo_size != sizeof (svs.clients[0].userinfo)
	 || h->s2c_connection != S2C_CONNECTION || h->protocol_version != PROTOCOL_VERSION
	 || h->protocol_version_ext != PROTOCOL_VERSION_EXT
	 || h->protocol_version_hexenwail_1 != PROTOCOL_VERSION_HEXENWAIL_1
	 || h->num_spawn_parms != NUM_SPAWN_PARMS
	 || h->whensaid_count != (int) (sizeof (svs.clients[0].whensaid) / sizeof (svs.clients[0].whensaid[0]))
	 || h->whensaid_count != 10 || h->a2c_print != A2C_PRINT || h->max_info_string != MAX_INFO_STRING
	 || SvMainHw_Protocol () != sv_protocol || SvMainHw_MaxClients () != &maxclients
	 || SvMainHw_MaxSpectators () != &maxspectators)
	{
		fprintf (stderr, "sv_main_hw driver (h4b): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	/* the two passwords as the C declares them, before registration */
	if (!cvar_is (&password, "password", "") || !cvar_is (&spectator_password, "spectator_password", ""))
	{
		fprintf (stderr, "sv_main_hw driver (h4b): FAIL, the password cvars are not the C's\n");
		return 1;
	}
#ifndef GENERATE
	if (SvMainHw_TestNetAdrSize () != sizeof (netadr_t) || SvMainHw_TestClientTempSize () < sizeof (client_t))
	{
		fprintf (stderr, "FAIL: incompatible netadr_t or client_t size\n");
		return 1;
	}
	fprintf (stderr, "layouts: client_t (%zu bytes, the Rust's temp holds %zu), netadr_t, the facts table and the constants agree\n",
		sizeof (client_t), SvMainHw_TestClientTempSize ());

	/* the guard on the temp: MISMATCH, so h4b_mutants.sh counts a kill */
	{
		static const char	*const what[4] = { "sizeof (client_t)", "the buffer's size", "one byte more", "SIZE_MAX" };
		const size_t	sizes[4] = { sizeof (client_t), SvMainHw_TestClientTempSize (),
					     SvMainHw_TestClientTempSize () + 1, SIZE_MAX };
		const int	want[4] = { 0, 0, 1, 1 };
		int		got;

		for (j = 0; j < 4; j++)
		{
			got = temp_guard_stops (sizes[j]);
			if (got != want[j])
			{
				fprintf (stderr, "MISMATCH directed: client_temp (%s, %zu) %s, expected it to %s\n", what[j], sizes[j],
					got == 1 ? "stopped in SV_Error" : got == 0 ? "returned the buffer" : "returned another pointer",
					want[j] ? "stop in SV_Error" : "return the buffer");
				fprintf (stderr, "sv_main_hw driver (h4b): FAIL (the client_temp guard)\n");
				return 1;
			}
			if (got == 1 && !strstr (sv_error_msg, "client_t is"))
			{
				fprintf (stderr, "MISMATCH directed: client_temp (%s) stopped with \"%s\"\n", what[j], sv_error_msg);
				fprintf (stderr, "sv_main_hw driver (h4b): FAIL (the client_temp guard)\n");
				return 1;
			}
		}
		fprintf (stderr, "client_temp guard: returns the buffer for %zu and %zu bytes, stops in SV_Error for %zu and SIZE_MAX (\"%s\")\n",
			sizes[0], sizes[1], sizes[2], sv_error_msg);
	}

#endif

	/* documentation addresses (RFC 5737), two sharing an ip */
	for (j = 0; j < NADR; j++)
	{
		static const byte	nets[3][3] = { { 192, 0, 2 }, { 198, 51, 100 }, { 203, 0, 113 } };

		adr_pool[j].ip[0] = nets[j % 3][0];
		adr_pool[j].ip[1] = nets[j % 3][1];
		adr_pool[j].ip[2] = nets[j % 3][2];
		adr_pool[j].ip[3] = (byte) (10 + j / 3);
		adr_pool[j].port = (unsigned short) (27500 + j);
		adr_pool[j].pad = (unsigned short) (j & 1 ? 0xbeef : 0);
	}
	adr_pool[NADR - 1] = adr_pool[0];
	adr_pool[NADR - 1].port = 27600;	/* same ip, another port */
	memset (svs.clients, PATTERN, sizeof (svs.clients));

#ifndef GENERATE
	if (argc == 2 && !strcmp (argv[1], "properties"))
	{
		properties ();
		return 0;
	}
	if (argc == 2)
		ncases = atol (argv[1]);
#endif
	if (ncases <= 0 || ncases > CASES || ncases % BATCH)
		return 2;
	for (i = 0; i < ncases; i++)
	{
		rng = 0x6a09e667f3bcc908ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_state ();
		gen_ops ();
		outcomes[O_CASES]++;

		run_side (PRIMARY);
		finish_case (i, logs[PRIMARY], loglen[PRIMARY], i % 31 == 0);
#ifdef GENERATE
		run_side (FAST);
		if (!same_log (PRIMARY, FAST) || slot_differs)
		{
			fm++;
			if (getenv ("HARNESS_DIAG") && fm <= 4)
				fprintf (stderr, "DIAG case #%ld: the -ffast-math C differs\n", i);
		}
#endif
	}

	fprintf (stderr, "outcomes:");
	for (j = 0; j < O_NUM; j++)
	{
		fprintf (stderr, " %s=%ld", outcome_names[j], outcomes[j]);
		if (ncases == CASES && outcomes[j] < minimum[j])
		{
			fprintf (stderr, "\nFAIL: need at least %ld %s\n", minimum[j], outcome_names[j]);
			return 1;
		}
	}
	fprintf (stderr, "\n");
#ifdef GENERATE
	fprintf (stderr, "engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases\n", fm, i);

	if (fm)
		return 1;
#elif defined(VM_CALLBACKS)
	check_failures ();
#endif
	return 0;
}
