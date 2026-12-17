/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h4a_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's client drop and the frame helpers around it (sv_main.c's
 * SV_DropClient, SV_CheckTimeouts, SV_GetConsoleCommands and SV_CheckVars,
 * and the timeout, zombietime, password and spectator_password cvars, #469
 * slice H4a), in one binary.
 *
 * run_h4a_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_h4a.c: c_*, built as plain
 * IEEE C, which the Rust must match byte for byte, and f_*, built with the
 * engine's -O2 -ffast-math, whose differences from c_* are counted and
 * printed.  Each copy has its own four cvars, as the C's are static; the
 * Rust's are the exported ones.
 *
 * Each case, from one seed: the server's state (all MAX_CLIENTS clients as
 * the four read and write them: state, spectator, name, userinfo, download,
 * netchan.message and its buffer, netchan.last_received,
 * connection_started, old_frags and what SV_FullClientUpdate reads; their
 * edicts' frags, puzzle_inv1 and level; sv.edicts, sometimes offset so
 * EDICT_TO_PROG's int truncates; sv.reliable_datagram, sometimes without
 * allowoverflow; sv_globals.self, ClientDisconnect, the siege globals;
 * SpectatorDisconnect; dmMode; realtime; svs.info, sometimes full; the four
 * cvars' values, strings and flags), then one to four calls: SV_DropClient
 * on a client in any state, SV_CheckTimeouts, SV_GetConsoleCommands over a
 * scripted terminal, or SV_CheckVars after setting the two passwords' flags.
 * The same state and calls go to each side.
 *
 * The callees are the engine's where both sides can share them -- the Rust
 * archive's MSG_WriteByte, SZ_GetSpace, SV_FullClientUpdate, SV_CalcPing and
 * Info_SetValueForKey -- and the harness's where they reach the rest of the
 * server, each recording its call: PR_ExecuteProgram (with sv_globals.self
 * as it stands; QuakeC is not run, see below), PR_GetString, CON_Printf,
 * SV_BroadcastPrintf, Sys_ConsoleInput, Cbuf_AddText, va, fclose (wrapped,
 * -Wl,--wrap=fclose; the downloads are fake FILE pointers) and Sys_Error,
 * which SZ_GetSpace calls when sv.reliable_datagram overflows without
 * allowoverflow: it records the call and ends the case's calls, as the
 * engine would end the server.
 *
 * QuakeC.  SV_DropClient runs ClientDisconnect or SpectatorDisconnect, and
 * what the progs do there is not this slice's code.  The C's observable
 * contract with them is the sequence of calls (which function, under which
 * self) and which of the client's fields it reads after they return.  So the
 * PR_ExecuteProgram stub, after recording the call, does in some cases what
 * the progs could do through their builtins: changes the dropped client's
 * edict (frags, puzzle_inv1), the timeout and zombietime cvars (cvar_set),
 * and, standing in for any engine path a builtin reaches, the client's
 * spectator flag, name and download.  A port that read any of them before
 * the call where the C reads them after would differ.
 *
 * Compared byte for byte, C against Rust: every call above in order with its
 * arguments; after each call, every client that differs from its seeded
 * state (state, spectator, name, userinfo, download, netchan.message's
 * cursize, overflowed and bytes, last_received and connection_started as
 * bit patterns, old_frags), every edict's frags and puzzle_inv1,
 * sv.reliable_datagram's cursize, overflowed and bytes, sv_globals.self,
 * each cvar's flags, string and value, and svs.info; at the end of the case
 * all edicts and, in one case in 97, all of svs.
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_main_hw_target.h"

#include <float.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice (c_ref_h4a.c) */
#define REF_DECLS(p) \
	void p##SV_DropClient (client_t *drop); \
	void p##SV_CheckTimeouts (void); \
	void p##SV_GetConsoleCommands (void); \
	void p##SV_CheckVars (void); \
	cvar_t *p##Timeout (void); \
	cvar_t *p##Zombietime (void); \
	cvar_t *p##Password (void); \
	cvar_t *p##SpectatorPassword (void);
REF_DECLS(c_)
REF_DECLS(f_)

/* the Rust */
void SV_CheckTimeouts (void);
void SV_GetConsoleCommands (void);
void SV_CheckVars (void);
extern cvar_t	timeout, zombietime, password, spectator_password;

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
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};
cvar_t		sv_highchars = {"sv_highchars", "1", CVAR_NONE};
/* and sv_protocol, maxclients and maxspectators, which sv_main_hw_target.c
 * reads for slice H4b */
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

static edict_t	edicts[MAX_CLIENTS + 1];
static int	g_self, g_clientdisconnect;
static float	def_losses, att_losses;

#define MAXOPS		4
#define LOGMAX		(1 << 20)
#define NFILES		8
#define MAXLINES	5

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };

typedef struct
{
	void		(*drop) (client_t *), (*timeouts) (void), (*console) (void), (*checkvars) (void);
	cvar_t		*timeout, *zombietime, *password, *spectator_password;
} side_t;

static side_t	sides[NSIDES];
static int	side;

/* fake download files: compared with NULL and passed to fclose only */
static long	fake_files[NFILES];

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

static uint64_t fnv (const void *p, size_t n)
{
	const byte	*b = p;
	uint64_t	h = 1469598103934665603ull;
	size_t		i;

	for (i = 0; i < n; i++)
		h = (h ^ b[i]) * 1099511628211ull;
	return h;
}

static uint64_t bits64 (double d)	{ uint64_t u; memcpy (&u, &d, sizeof (u)); return u; }
static uint32_t bits32 (float f)	{ uint32_t u; memcpy (&u, &f, sizeof (u)); return u; }

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_OPS,
	O_DROP, O_DROP_PLAYER, O_DROP_SPEC_PROG, O_DROP_SPEC_NOPROG, O_DROP_SIEGE_PIECE, O_DROP_SIEGE_NOPIECE,
	O_DROP_UNSPAWNED, O_DROP_DOWNLOAD, O_DROP_MSG_OVERFLOW, O_DROP_TRUNC_SELF,
	O_PROG_MUTATE, O_FATAL,
	O_TIMEOUTS, O_TO_DROPPED, O_TO_KEPT, O_TO_ZOMBIE_FREED, O_TO_ZOMBIE_KEPT, O_TO_ODD_TIME, O_TO_EDGE,
	O_CONSOLE, O_CONSOLE_LINES, O_CONSOLE_EMPTY,
	O_CHECKVARS, O_CV_UNCHANGED, O_CV_V0, O_CV_V1, O_CV_V2, O_CV_V3, O_CV_NONE_UPPER, O_CV_REFUSED, O_CV_EDGE,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "ops",
	"drop", "drop_player", "drop_spec_prog", "drop_spec_noprog", "drop_siege_piece", "drop_siege_nopiece",
	"drop_unspawned", "drop_download", "drop_msg_overflow", "drop_trunc_self",
	"prog_mutate", "fatal",
	"timeouts", "to_dropped", "to_kept", "to_zombie_freed", "to_zombie_kept", "to_odd_time", "to_edge",
	"console", "console_lines", "console_empty",
	"checkvars", "cv_unchanged", "cv_v0", "cv_v1", "cv_v2", "cv_v3", "cv_none_upper", "cv_refused", "cv_edge",
};
static long	outcomes[O_NUM];

static void count (int o)
{
	if (side == SIDE_C)
		outcomes[o]++;
}

/* --- the case ----------------------------------------------------------------- */

enum { OP_DROP, OP_TIMEOUTS, OP_CONSOLE, OP_CHECKVARS, OP_NUM };

typedef struct
{
	int		kind;
	int		target;			/* OP_DROP */
	int		nlines;			/* OP_CONSOLE */
	const char	*lines[MAXLINES];
	unsigned int	pw_flags, spw_flags;	/* OP_CHECKVARS */
	int		set_flags;
} op_t;

typedef struct
{
	int		state, spectator, userid, old_frags, playerclass, siege_team, download;
	double		started;
	float		last_received;
	char		name[32];
	char		userinfo[MAX_INFO_STRING];
	float		ping[UPDATE_BACKUP];
	int		msg_cursize, msg_maxsize, msg_overflowed;
	float		frags, level;
	int		puzzle;
} pclient_t;

static struct
{
	pclient_t	cl[MAX_CLIENTS];
	double		realtime, svtime;
	float		timeout, zombietime;
	const char	*timeout_s, *zombietime_s;
	const char	*pw, *spw;
	unsigned int	pw_flags, spw_flags;
	char		info[MAX_SERVERINFO_STRING];
	int		dm, siege, spec_func, cd_func, self0;
	float		timelimit, fraglimit;
	ptrdiff_t	edicts_shift;
	int		rel_cursize, rel_allow;
	/* PR_ExecuteProgram's stand-in for the progs, by call number */
	int		prog_act[4];
	int		odd;		/* a NaN, an infinity or a narrowing past FLT_MAX */
	int		odd_clients;	/* some clients' times may be odd */
} proto;

static op_t	ops[MAXOPS];
static int	nops;

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.%";

static void rand_str (char *out, int n, const char *alphabet)
{
	int	i, m = (int) strlen (alphabet);

	for (i = 0; i < n; i++)
		out[i] = alphabet[irand (m)];
	out[n] = 0;
}

static double odd_double (void)
{
	switch (irand (5))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	case 3: return 1e300;
	default: return -1e300;
	}
}

static float odd_float (void)
{
	switch (irand (4))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	default: return 3e38f;
	}
}

static void gen_client (pclient_t *c)
{
	int	k;

	memset (c, 0, sizeof (*c));
	switch (irand (12))
	{
	case 0: case 1: c->state = cs_free; break;
	case 2: case 3: c->state = cs_zombie; break;
	case 4: case 5: case 6: c->state = cs_connected; break;
	case 7: c->state = chance (50) ? 7 : -1; break;
	default: c->state = cs_spawned; break;
	}
	c->spectator = chance (70) ? 0 : chance (70) ? 1 : 2 + irand (5);
	c->userid = (int) rnd () % 3000;
	c->old_frags = irand (200) - 20;
	c->playerclass = irand (7);
	c->siege_team = irand (3);
	c->download = chance (20) ? 1 + irand (NFILES - 1) : 0;
	/* around the timeout and the zombie time, and now and then odd */
	switch (irand (6))
	{
	case 0: c->last_received = (float) (proto.realtime - proto.timeout); break;
	case 1: c->last_received = nextafterf ((float) (proto.realtime - proto.timeout), chance (50) ? INFINITY : -INFINITY); break;
	case 2: c->last_received = (float) (proto.realtime - irand (200)); break;
	default: c->last_received = (float) (proto.realtime - (double) irand (130000) / 1000.0); break;
	}
	if (proto.odd_clients && chance (10))
		c->last_received = odd_float ();
	switch (irand (6))
	{
	case 0: c->started = proto.realtime - proto.zombietime; break;
	case 1: c->started = nextafter (proto.realtime - proto.zombietime, chance (50) ? INFINITY : -INFINITY); break;
	default: c->started = proto.realtime - (double) irand (5000) / 1000.0; break;
	}
	if (proto.odd_clients && chance (10))
		c->started = odd_double ();
	if (!isfinite (c->last_received) || !isfinite (c->started) || !isfinite (proto.realtime - c->started))
		proto.odd = 1;
	rand_str (c->name, chance (10) ? 31 : irand (31), printable);
	c->userinfo[0] = 0;
	if (chance (60))
	{
		snprintf (c->userinfo, sizeof (c->userinfo), "\\name\\%s\\topcolor\\%d", c->name[0] ? "p" : "", irand (14));
		if (chance (40))
			q_strlcat (c->userinfo, "\\_pw\\fake", sizeof (c->userinfo));
	}
	if (chance (10))
	{
		/* full: MAX_INFO_STRING - 1 bytes */
		memset (c->userinfo, 'u', sizeof (c->userinfo) - 1);
		c->userinfo[0] = '\\';
		c->userinfo[5] = '\\';
		c->userinfo[sizeof (c->userinfo) - 1] = 0;
	}
	for (k = 0; k < UPDATE_BACKUP; k++)
		c->ping[k] = chance (60) ? (float) irand (400) / 1000.0f : 0.0f;
	c->msg_maxsize = HWNET_MAX_MSGLEN;
	switch (irand (6))
	{
	case 0: c->msg_cursize = HWNET_MAX_MSGLEN; break;		/* the disconnect overflows */
	case 1: c->msg_cursize = HWNET_MAX_MSGLEN - 1; break;	/* it just fits */
	default: c->msg_cursize = irand (400); break;
	}
	c->msg_overflowed = chance (5);
	c->frags = chance (90) ? (float) (irand (100) - 10) : odd_float ();
	c->level = (float) irand (40);
	c->puzzle = chance (50) ? 0 : irand (12) - 2;
}

static const char *pick_pw (void)
{
	static const char *const	pws[] = { "", "", "none", "NONE", "None", "fake-pass", "x", "none ", "nonex", "\"q" };

	return pws[irand ((int) (sizeof (pws) / sizeof (pws[0])))];
}

static unsigned int pick_flags (void)
{
	unsigned int	fl = rnd () & 0xff;

	if (chance (30))
		fl |= CVAR_CHANGED;
	else if (chance (40))
		fl &= ~CVAR_CHANGED;
	if (chance (5))
		fl |= 0x80000000u;
	return fl;
}

static void gen_state (void)
{
	int	k;

	memset (&proto, 0, sizeof (proto));
	proto.realtime = chance (97) ? 10.0 + (double) irand (200000) + (double) irand (1000) / 1000.0 : odd_double ();
	switch (irand (8))
	{
	case 0: proto.timeout = (float) (irand (300) - 20); proto.timeout_s = "rand"; break;
	case 1: proto.timeout = 0.5f; proto.timeout_s = "0.5"; break;
	case 2: proto.timeout = chance (50) ? odd_float () : 1e30f; proto.timeout_s = "odd"; break;
	default: proto.timeout = 65.0f; proto.timeout_s = "65"; break;
	}
	switch (irand (6))
	{
	case 0: proto.zombietime = (float) irand (20) - 2.0f; proto.zombietime_s = "rand"; break;
	case 1: proto.zombietime = chance (50) ? odd_float () : 0.1f; proto.zombietime_s = "odd"; break;
	default: proto.zombietime = 2.0f; proto.zombietime_s = "2"; break;
	}
	if (!isfinite (proto.realtime) || !isfinite (proto.timeout) || !isfinite (proto.zombietime)
	 || fabs (proto.realtime - proto.timeout) > FLT_MAX)
		proto.odd = 1;
	proto.odd_clients = chance (20);
	for (k = 0; k < MAX_CLIENTS; k++)
		gen_client (&proto.cl[k]);
	proto.svtime = (double) irand (10000);
	proto.pw = pick_pw ();
	proto.spw = pick_pw ();
	proto.pw_flags = pick_flags ();
	proto.spw_flags = pick_flags ();
	/* svs.info: short, or nearly full so a needpass is refused */
	if (chance (15))
	{
		memset (proto.info, 'i', MAX_SERVERINFO_STRING - 1 - irand (16));
		proto.info[0] = '\\';
		proto.info[8] = '\\';
	}
	else
	{
		snprintf (proto.info, sizeof (proto.info), "\\hostname\\fake%s", chance (30) ? "\\needpass\\3" : "");
		if (chance (20))
			q_strlcat (proto.info, "\\needpass\\1", sizeof (proto.info));
	}
	proto.dm = chance (40) ? DM_SIEGE : irand (5);
	proto.siege = chance (70);
	proto.spec_func = chance (50) ? 0 : 1 + irand (400);
	proto.cd_func = irand (400);
	proto.self0 = (int) rnd ();
	proto.timelimit = (float) irand (60);
	proto.fraglimit = (float) irand (60);
	switch (irand (10))
	{
	case 0: proto.edicts_shift = (ptrdiff_t) sizeof (edict_t); break;
	case 1: proto.edicts_shift = -(ptrdiff_t) 0x100000000ll + 1234; break;	/* the int truncates */
	default: proto.edicts_shift = 0; break;
	}
	proto.rel_allow = chance (85);
	proto.rel_cursize = proto.rel_allow ? (chance (20) ? MAX_MSGLEN - irand (300) : irand (4000))
		: (chance (90) ? irand (500) : MAX_MSGLEN - irand (400));
	for (k = 0; k < 4; k++)
		proto.prog_act[k] = chance (50) ? 0 : 1 + irand (6);
}

static const char *const	console_lines[] = {
	"status\n", "", "say hello %s\n", "map demo1\n", "quit", "\"\n", "kick 2\n"
};

static void gen_ops (void)
{
	int	k, j;

	nops = 1 + irand (MAXOPS);
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];

		memset (op, 0, sizeof (*op));
		op->kind = irand (OP_NUM);
		switch (op->kind)
		{
		case OP_DROP:
			op->target = irand (MAX_CLIENTS);
			break;
		case OP_CONSOLE:
			op->nlines = irand (MAXLINES + 1);
			for (j = 0; j < op->nlines; j++)
				op->lines[j] = console_lines[irand ((int) (sizeof (console_lines) / sizeof (console_lines[0])))];
			break;
		case OP_CHECKVARS:
			op->set_flags = chance (60);
			op->pw_flags = pick_flags ();
			op->spw_flags = pick_flags ();
			break;
		}
	}
}

/* --- the engine functions the port and the C call ----------------------------- */

static jmp_buf	fatal_jmp;
static int	fatal_armed;

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
}

void SV_BroadcastPrintf (int level, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("BROADCAST %d: ", level);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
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

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: SV_Error (%s)\n", error);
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

/* common.c's, as the engine compiles it.  None of the four calls it; it is
 * here for h4a_mutants.sh's mutant that tests "none" in any case, as
 * SVC_DirectConnect does. */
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

const char *PR_GetString (int num)
{
	logf_ ("GETSTRING %d\n", num);
	return (num % 3 == 0) ? "" : "puzzle piece";
}

static int	prog_calls;

/* the client whose edict self names, or -1 */
static int client_of_self (void)
{
	byte	*e = (byte *) sv.edicts + *sv_globals.self;
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
		if ((byte *) svs.clients[k].edict == e)
			return k;
	return -1;
}

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	int	k, act;

	logf_ ("PROG %d \"%s\" self %d\n", fnum, funcname, *sv_globals.self);
	act = proto.prog_act[prog_calls++ & 3];
	k = client_of_self ();
	if (!act || k < 0)
		return;
	count (O_PROG_MUTATE);
	switch (act)
	{
	case 1: svs.clients[k].spectator = !svs.clients[k].spectator; break;
	case 2: svs.clients[k].edict->v.frags = 77.0f; svs.clients[k].edict->v.puzzle_inv1 = 5; break;
	case 3: sides[side].zombietime->value = 1000.0f; sides[side].timeout->value = 1.0f; break;
	case 4: svs.clients[k].download = svs.clients[k].download ? NULL : (FILE *) &fake_files[NFILES - 1]; break;
	case 5: q_strlcpy (svs.clients[k].name, "renamed by progs", sizeof (svs.clients[k].name)); break;
	default: svs.clients[k].state = cs_connected; break;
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

static const op_t	*console_op;
static int		console_next;

const char *Sys_ConsoleInput (void)
{
	const char	*s = NULL;

	if (console_op && console_next < console_op->nlines)
		s = console_op->lines[console_next++];
	logf_ ("CONSOLEINPUT %s%s%s\n", s ? "\"" : "", s ? s : "NULL", s ? "\"" : "");
	return s;
}

void Cbuf_AddText (const char *text)
{
	logf_ ("CBUF \"%s\"\n", text);
}

char *va (const char *format, ...)
{
	static char	buf[4][1024];
	static int	n;
	char		*b = buf[n++ & 3];
	va_list		ap;

	va_start (ap, format);
	vsnprintf (b, sizeof (buf[0]), format, ap);
	va_end (ap);
	logf_ ("VA \"%s\" -> \"%s\"\n", format, b);
	return b;
}

/* --- one side ------------------------------------------------------------------ */

static void seed (void)
{
	int	k, j;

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
		memcpy (cl->name, p->name, sizeof (cl->name));
		memcpy (cl->userinfo, p->userinfo, sizeof (cl->userinfo));
		for (j = 0; j < UPDATE_BACKUP; j++)
			cl->frames[j].ping_time = p->ping[j];
		memset (&cl->netchan.message, 0, sizeof (cl->netchan.message));
		cl->netchan.message.allowoverflow = true;
		cl->netchan.message.data = cl->netchan.message_buf;
		cl->netchan.message.maxsize = p->msg_maxsize;
		cl->netchan.message.cursize = p->msg_cursize;
		cl->netchan.message.overflowed = p->msg_overflowed;
		/* main fills the buffers with 0xa5; each drop writes one byte, from
		 * the seeded cursize on or from 0 after an overflow clears the
		 * channel, at most MAXOPS a case, so those bytes are put back (the
		 * whole-svs comparison catches a write anywhere else) */
		for (j = 0; j < MAXOPS; j++)
		{
			cl->netchan.message_buf[j] = 0xa5;
			if (p->msg_cursize + j < (int) sizeof (cl->netchan.message_buf))
				cl->netchan.message_buf[p->msg_cursize + j] = 0xa5;
		}
		cl->edict = e;
		memset (e, 0, sizeof (*e));
		e->v.frags = p->frags;
		e->v.level = p->level;
		e->v.puzzle_inv1 = p->puzzle;
		e->v.health = 1.0f;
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
	sv_globals.self = &g_self;
	sv_globals.ClientDisconnect = &g_clientdisconnect;
	sv_globals.defLosses = proto.siege ? &def_losses : NULL;
	sv_globals.attLosses = &att_losses;
	def_losses = 3.0f;
	att_losses = 4.0f;
	SpectatorDisconnect = proto.spec_func;
	dmMode.integer = proto.dm;
	timelimit.value = proto.timelimit;
	fraglimit.value = proto.fraglimit;
	realtime = proto.realtime;
	memcpy (svs.info, proto.info, sizeof (svs.info));
}

static void seed_cvars (side_t *sd)
{
	sd->timeout->value = proto.timeout;
	sd->timeout->string = (char *) proto.timeout_s;
	sd->zombietime->value = proto.zombietime;
	sd->zombietime->string = (char *) proto.zombietime_s;
	sd->password->string = (char *) proto.pw;
	sd->password->flags = proto.pw_flags;
	sd->spectator_password->string = (char *) proto.spw;
	sd->spectator_password->flags = proto.spw_flags;
}

/* what one client is, for the per-call report */
static void log_client (int k)
{
	client_t	*cl = &svs.clients[k];
	long		*dl = (long *) cl->download;

	logf_ ("  client %d: state %d spec %d name \"%s\" info %016llx dl %d msg %d/%d/%d %016llx recv %08x started %016llx frags %d\n",
		k, cl->state, cl->spectator, cl->name,
		(unsigned long long) fnv (cl->userinfo, sizeof (cl->userinfo)),
		dl == NULL ? -1 : (dl >= fake_files && dl < fake_files + NFILES) ? (int) (dl - fake_files) : 99,
		cl->netchan.message.cursize, cl->netchan.message.overflowed, cl->netchan.message.allowoverflow,
		(unsigned long long) fnv (cl->netchan.message_buf, (size_t) cl->netchan.message.cursize),
		bits32 (cl->netchan.last_received), (unsigned long long) bits64 (cl->connection_started),
		cl->old_frags);
}

static int client_seeded (int k)
{
	client_t	*cl = &svs.clients[k];
	pclient_t	*p = &proto.cl[k];

	return cl->state == p->state && cl->spectator == p->spectator && cl->old_frags == p->old_frags
		&& cl->download == (p->download ? (FILE *) &fake_files[p->download] : NULL)
		&& bits64 (cl->connection_started) == bits64 (p->started)
		&& bits32 (cl->netchan.last_received) == bits32 (p->last_received)
		&& !memcmp (cl->name, p->name, sizeof (cl->name))
		&& !memcmp (cl->userinfo, p->userinfo, sizeof (cl->userinfo))
		&& cl->netchan.message.cursize == p->msg_cursize
		&& cl->netchan.message.overflowed == p->msg_overflowed
		&& cl->netchan.message.data == cl->netchan.message_buf
		&& cl->netchan.message.maxsize == p->msg_maxsize
		&& cl->edict == &edicts[k + 1];
}

static void report (const side_t *sd)
{
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
		if (!client_seeded (k))
			log_client (k);
	for (k = 0; k <= MAX_CLIENTS; k++)
		if (bits32 (edicts[k].v.frags) != bits32 (k ? proto.cl[k - 1].frags : 0.0f)
		 || edicts[k].v.puzzle_inv1 != (k ? proto.cl[k - 1].puzzle : 0))
			logf_ ("  edict %d: frags %08x puzzle %d\n", k, bits32 (edicts[k].v.frags), edicts[k].v.puzzle_inv1);
	logf_ ("  reliable %d/%d/%d %016llx self %d\n", sv.reliable_datagram.cursize,
		sv.reliable_datagram.overflowed, sv.reliable_datagram.allowoverflow,
		(unsigned long long) fnv (sv.reliable_datagram_buf, (size_t) sv.reliable_datagram.cursize), *sv_globals.self);
	logf_ ("  cvars timeout %08x \"%s\" %u zombietime %08x \"%s\" %u password \"%s\" %08x spectator_password \"%s\" %08x\n",
		bits32 (sd->timeout->value), sd->timeout->string, sd->timeout->flags,
		bits32 (sd->zombietime->value), sd->zombietime->string, sd->zombietime->flags,
		sd->password->string, sd->password->flags, sd->spectator_password->string, sd->spectator_password->flags);
	logf_ ("  info \"%s\"\n", svs.info);
}

/* classify the C side's call before it runs, from the state it will read */
static void classify_drop (const client_t *cl)
{
	count (O_DROP);
	if (cl->state == cs_spawned)
	{
		if (!cl->spectator)
			count (O_DROP_PLAYER);
		else
			count (SpectatorDisconnect ? O_DROP_SPEC_PROG : O_DROP_SPEC_NOPROG);
		if ((!cl->spectator || SpectatorDisconnect) && proto.edicts_shift < 0)
			count (O_DROP_TRUNC_SELF);
	}
	else if (dmMode.integer == DM_SIEGE && sv_globals.defLosses)
		count (cl->edict->v.puzzle_inv1 % 3 ? O_DROP_SIEGE_PIECE : O_DROP_SIEGE_NOPIECE);
	else
		count (O_DROP_UNSPAWNED);
	if (cl->download)
		count (O_DROP_DOWNLOAD);
	if (cl->netchan.message.cursize + 1 > cl->netchan.message.maxsize)
		count (O_DROP_MSG_OVERFLOW);
}

static void classify_timeouts (const side_t *sd)
{
	float	droptime = realtime - sd->timeout->value;
	int	k;

	count (O_TIMEOUTS);
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		const client_t	*cl = &svs.clients[k];

		if (!isfinite (cl->netchan.last_received) || !isfinite (droptime) || !isfinite (cl->connection_started))
			count (O_TO_ODD_TIME);
		if (cl->state == cs_connected || cl->state == cs_spawned)
		{
			count (cl->netchan.last_received < droptime ? O_TO_DROPPED : O_TO_KEPT);
			if (cl->netchan.last_received == droptime)
				count (O_TO_EDGE);
		}
		else if (cl->state == cs_zombie)
		{
			count (realtime - cl->connection_started > sd->zombietime->value ? O_TO_ZOMBIE_FREED : O_TO_ZOMBIE_KEPT);
			if (realtime - cl->connection_started == sd->zombietime->value)
				count (O_TO_EDGE);
		}
	}
}

static void classify_checkvars (const side_t *sd)
{
	int	v = 0;

	count (O_CHECKVARS);
	if (!((sd->password->flags | sd->spectator_password->flags) & CVAR_CHANGED))
	{
		count (O_CV_UNCHANGED);
		return;
	}
	if (sd->password->string[0] && strcmp (sd->password->string, "none"))
		v |= 1;
	if (sd->spectator_password->string[0] && strcmp (sd->spectator_password->string, "none"))
		v |= 2;
	count (O_CV_V0 + v);
	if (!strcmp (sd->password->string, "NONE") || !strcmp (sd->spectator_password->string, "NONE"))
		count (O_CV_NONE_UPPER);
	/* `\needpass\N' needs 11 bytes and the NUL one more: refused, or
	 * fitting with no byte to spare (the nearly full svs.info has no
	 * needpass to remove first) */
	if (v && strlen (svs.info) + 12 > MAX_SERVERINFO_STRING)
		count (O_CV_REFUSED);
	if (v && strlen (svs.info) + 12 == MAX_SERVERINFO_STRING)
		count (O_CV_EDGE);
}

static int	svs_check;
static server_static_t	svs_saved;
static edict_t	edicts_saved[MAX_CLIENTS + 1];
static int	whole_svs_differs, edicts_differ;

static void run_side (int s)
{
	side_t	*sd = &sides[s];
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	prog_calls = 0;
	seed ();
	seed_cvars (sd);

	fatal_armed = 1;
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];

		count (O_OPS);
		if (setjmp (fatal_jmp))
		{
			logf_ ("-- the case ends: fatal\n");
			break;
		}
		switch (op->kind)
		{
		case OP_DROP:
			logf_ ("-- SV_DropClient %d\n", op->target);
			classify_drop (&svs.clients[op->target]);
			sd->drop (&svs.clients[op->target]);
			break;
		case OP_TIMEOUTS:
			logf_ ("-- SV_CheckTimeouts\n");
			classify_timeouts (sd);
			sd->timeouts ();
			break;
		case OP_CONSOLE:
			logf_ ("-- SV_GetConsoleCommands\n");
			count (O_CONSOLE);
			for (int j = 0; j < op->nlines; j++)
			{
				count (O_CONSOLE_LINES);
				if (!op->lines[j][0])
					count (O_CONSOLE_EMPTY);
			}
			console_op = op;
			console_next = 0;
			sd->console ();
			console_op = NULL;
			break;
		default:
			if (op->set_flags)
			{
				sd->password->flags = op->pw_flags;
				sd->spectator_password->flags = op->spw_flags;
			}
			logf_ ("-- SV_CheckVars\n");
			classify_checkvars (sd);
			sd->checkvars ();
			break;
		}
		report (sd);
	}
	fatal_armed = 0;

	if (s == SIDE_C)
	{
		memcpy (edicts_saved, edicts, sizeof (edicts));
		if (svs_check)
			memcpy (&svs_saved, &svs, sizeof (svs));
	}
	else if (s == SIDE_RUST)
	{
		edicts_differ = memcmp (edicts_saved, edicts, sizeof (edicts)) != 0;
		whole_svs_differs = svs_check && memcmp (&svs_saved, &svs, sizeof (svs)) != 0;
	}
}

static int same_log (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

/* --- main --------------------------------------------------------------------- */

static long	mismatches;

static void mismatch (long i, const char *what)
{
	size_t	at = 0;

	mismatches++;
	if (mismatches > 10)
		return;
	while (at < loglen[SIDE_C] && at < loglen[SIDE_RUST] && logs[SIDE_C][at] == logs[SIDE_RUST][at])
		at++;
	at = at > 300 ? at - 300 : 0;
	printf ("MISMATCH case #%ld: %s\n", i, what);
	printf ("    C    \"%.900s\"\n    Rust \"%.900s\"\n", logs[SIDE_C] + at, logs[SIDE_RUST] + at);
}

static int cvar_is (const cvar_t *a, const cvar_t *b)
{
	return !strcmp (a->name, b->name) && !strcmp (a->string, b->string) && a->flags == b->flags
		&& a->value == b->value && a->integer == b->integer && !a->callback && !a->next
		&& !a->default_string && !b->callback && !b->next && !b->default_string;
}

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_plain = 0, odd_cases = 0;
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;

	sides[SIDE_C] = (side_t) { c_SV_DropClient, c_SV_CheckTimeouts, c_SV_GetConsoleCommands, c_SV_CheckVars,
		c_Timeout (), c_Zombietime (), c_Password (), c_SpectatorPassword () };
	sides[SIDE_F] = (side_t) { f_SV_DropClient, f_SV_CheckTimeouts, f_SV_GetConsoleCommands, f_SV_CheckVars,
		f_Timeout (), f_Zombietime (), f_Password (), f_SpectatorPassword () };
	sides[SIDE_RUST] = (side_t) { SV_DropClient, SV_CheckTimeouts, SV_GetConsoleCommands, SV_CheckVars,
		&timeout, &zombietime, &password, &spectator_password };

	if (h->client_netchan_message != offsetof (client_t, netchan.message)
	 || h->client_netchan_last_received != offsetof (client_t, netchan.last_received)
	 || h->client_download != offsetof (client_t, download)
	 || h->v_frags != offsetof (entvars_t, frags) || h->v_puzzle_inv1 != offsetof (entvars_t, puzzle_inv1)
	 || h->cs_free != cs_free || h->cs_zombie != cs_zombie || h->msg_disconnect != svc_disconnect
	 || h->print_high != PRINT_HIGH || h->cvar_changed != (int) CVAR_CHANGED
	 || h->max_serverinfo_string != MAX_SERVERINFO_STRING
	 || h->userinfo_size != sizeof (svs.clients[0].userinfo)
	 || SvMainHw_ReliableDatagram () != &sv.reliable_datagram || SvMainHw_GlobalSelf () != sv_globals.self
	 || SvMainHw_Svs () != (unsigned char *) &svs)
	{
		printf ("sv_main_hw differential harness (h4a): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	/* the cvars as the C declares them, before registration */
	if (!cvar_is (&timeout, c_Timeout ()) || !cvar_is (&zombietime, c_Zombietime ())
	 || !cvar_is (&password, c_Password ()) || !cvar_is (&spectator_password, c_SpectatorPassword ())
	 || strcmp (timeout.string, "65") || strcmp (zombietime.string, "2"))
	{
		printf ("sv_main_hw differential harness (h4a): FAIL, the four cvars are not the C's\n");
		return 1;
	}
	printf ("layouts: client_t, entvars_t, the facts table, the constants and the four cvars agree\n");
	for (j = 0; j < MAX_CLIENTS; j++)
		memset (svs.clients[j].netchan.message_buf, 0xa5, sizeof (svs.clients[j].netchan.message_buf));

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x5be0cd19137e2179ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_state ();
		gen_ops ();
		svs_check = i % 97 == 0;
		odd_cases += proto.odd;
		outcomes[O_CASES]++;

		run_side (SIDE_C);
		run_side (SIDE_F);
		if (!same_log (SIDE_C, SIDE_F))
		{
			fm++;
			fm_plain += !proto.odd;
			if (getenv ("HARNESS_DIAG") && fm <= 4)
				printf ("DIAG case #%ld: the -ffast-math C differs (%s inputs)\n", i,
					proto.odd ? "non-finite or out-of-range" : "finite");
		}
		run_side (SIDE_RUST);

		if (!same_log (SIDE_C, SIDE_RUST))
			mismatch (i, "the call log");
		else if (edicts_differ)
			mismatch (i, "the edicts");
		else if (whole_svs_differs)
			mismatch (i, "svs");

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases, %ld of them with every time finite and in range (%ld cases had a NaN, an infinity or a narrowing past FLT_MAX)\n",
		fm, i, fm_plain, odd_cases);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (h4a): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_hw differential harness (h4a): PASS (%ld cases, byte for byte: every PR_ExecuteProgram with its self, PR_GetString, console line, broadcast, fclose, terminal read, Cbuf_AddText, va and fatal call, each client the calls changed, the edicts, sv.reliable_datagram, sv_globals.self, the four cvars and svs.info after each call, and all of svs in one case in 97)\n", i);
	return 0;
}
