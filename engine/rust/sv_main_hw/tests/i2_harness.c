/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * i2_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's server init (sv_main.c's SV_Callback_Serverinfo, SV_InitLocal
 * and SV_Init, #469 slice I2), in one binary.
 *
 * run_i2_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_i2.c: the c_ functions,
 * built as plain IEEE C, which the Rust must match byte for byte, and the f_
 * ones, built with the engine's -O2 -ffast-math, whose differences from them
 * are counted.  SV_InitLocal is reached through SV_Init (it is static in the
 * C and private in the Rust), and SV_Callback_Serverinfo through the pointer
 * each side hands Cvar_SetCallback, as the engine's cvar code reaches it.
 * Every file is compiled with SOURCE_DATE_EPOCH pinned, so the C's
 * "Exe: " __TIME__ " " __DATE__ line and the one sv_main_hw_target.c hands
 * the Rust are the same bytes, as they are in a nix build of the engine.
 *
 * Each case, from one seed: the command line (no -protocol, -protocol with
 * each accepted value or a refused one -- a number, a word, empty, out of
 * int range --, -protocol last with no value, twice, behind NULL entries or
 * followed by another switch; -developer or not, its look-alikes; -port or
 * not), host_parms->membase and memsize, realtime (now and then a NaN or an
 * infinity), sv_protocol, host_hunklevel and host_initialized before the
 * call, sv.state, svs.info (empty, short, or too full for "*version"), the
 * fraglog fields and buffers, localmodels' stale bytes and what
 * Hunk_LowMark returns.  Then SV_Init, once per side.
 *
 * The callees record their calls: CON_Printf (the flags, the format as
 * passed and what it prints), COM_CheckParm (common.c's search, copied),
 * Sys_Error and SV_Error (the checked Rust entry returns the failure),
 * Memory_Init, HuffInit, Cbuf_Init, Cmd_Init, COM_Init, FS_Init,
 * PR_Init, Mod_Init, SV_InitOperatorCommands, SV_UserInit, Pmove_Init,
 * Hunk_AllocName, Hunk_LowMark, Cvar_RegisterVariable, Cvar_SetCallback
 * (which cvar, and which function: the harness's SV_DebugMoveStep_Changed,
 * NULL, or the side's n-th distinct other one), Cvar_Set, Cvar_LockVar,
 * Cvar_UnlockAll, Cmd_AddCommand (the name and which of the four
 * sv_main_hw.rs commands), Cbuf_InsertText, Cbuf_Execute, Cmd_StuffCmds_f,
 * Cmd_ExecuteString, va, SV_BroadcastCommand, and SV_InitNet's NET_Init and
 * Netchan_Init (SV_InitNet, SZ_Init and the Info_* setters are the Rust
 * archive's, run for real on all three sides).  Each then, as a script the
 * case carries says, changes something the code reads after the call: the
 * command line's argc or one of its words, sv.state, host_parms->membase or
 * memsize, realtime,
 * svs.info, sv_protocol, a stale localmodels entry, the fraglog fields,
 * host_hunklevel and host_initialized, or Hunk_LowMark's next value.  A port
 * that read any of them early, or wrote any of them late, would differ.
 *
 * After SV_Init, up to six of the callbacks each side registered are called
 * on their cvars with a new value (quotes, backslashes, long ones), as
 * Cvar_Set would, and now and then on a cvar named "*star", which no engine
 * cvar is (Info_SetValueForKey refuses a star key where
 * Info_SetValueForStarKey would store it): SV_Callback_Serverinfo's
 * Info_SetValueForKey and SV_BroadcastCommand are recorded.
 *
 * Compared byte for byte, C against Rust: every call above in order with its
 * arguments; after SV_Init, sv_protocol, host_hunklevel, host_initialized,
 * sv.state, argc, memsize, realtime, svs.info, the fraglog sequence, time
 * and both sizebufs, svs.last_heartbeat and all of localmodels; after the
 * callbacks, svs.info again; in one case in 13, all of svs.
 *
 * The -ffast-math copy: the only float arithmetic is the heap line's
 * `host_parms->memsize/(1024*1024.0)'; its differences from the IEEE copy
 * are counted, and run_i2_harness.sh fails on any.
 */

#include "quakedef.h"
#include "sv_main_hw_target.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice (c_ref_i2.c) */
void c_SV_Init (void);
void f_SV_Init (void);

/* the Rust: SV_Init keeps its host.h prototype; the four packet-filter
 * commands SV_InitLocal registers (slice H2) and the I2 table's layout
 * accessors */
void SV_AddIP_f (void);
void SV_RemoveIP_f (void);
void SV_ListIP_f (void);
void SV_WriteIP_f (void);
size_t SvMainHwInitFacts_sizeof (void);
size_t SvMainHwInitFacts_offsetof_engine_version (void);
size_t SvMainHwInitFacts_offsetof_print_termonly (void);
size_t SvMainHwInitFacts_offsetof_developer (void);
size_t SvMainHwInitFacts_offsetof_sv_ce_max_size (void);

/* --- the engine's storage --------------------------------------------------- */

/* what sv_main_hw_target.c reads for the earlier slices */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_logfile;
FILE		*sv_fraglogfile;
netadr_t	master_adr[MAX_MASTERS];
quakeparms_t	*host_parms;
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
double		realtime;
func_t		SpectatorDisconnect;
int		sv_protocol;

/* sv_main.c's, as it defines them, and the rest SV_InitLocal registers */
qboolean	host_initialized;
int		host_hunklevel;
char		localmodels[MAX_MODELS][8];

cvar_t	sv_mintic = {"sv_mintic", "0.03", CVAR_NONE};
cvar_t	sv_maxtic = {"sv_maxtic", "0.1", CVAR_NONE};
cvar_t	developer = {"developer", "0", CVAR_NONE};
cvar_t	sv_highchars = {"sv_highchars", "1", CVAR_NONE};
cvar_t	sv_phs = {"sv_phs", "1", CVAR_NONE};
cvar_t	sv_namedistance = {"sv_namedistance", "600", CVAR_NONE};
cvar_t	allow_download = {"allow_download", "1", CVAR_NONE};
cvar_t	allow_download_skins = {"allow_download_skins", "1", CVAR_NONE};
cvar_t	allow_download_models = {"allow_download_models", "1", CVAR_NONE};
cvar_t	allow_download_sounds = {"allow_download_sounds", "1", CVAR_NONE};
cvar_t	allow_download_maps = {"allow_download_maps", "1", CVAR_NONE};
cvar_t	fraglimit = {"fraglimit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	timelimit = {"timelimit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	teamplay = {"teamplay", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	samelevel = {"samelevel", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	maxclients = {"maxclients","8", CVAR_SERVERINFO};
cvar_t	maxspectators = {"maxspectators","8", CVAR_SERVERINFO};
cvar_t	skill = {"skill","1", CVAR_NONE};
cvar_t	coop = {"coop", "0", CVAR_SERVERINFO};
cvar_t	deathmatch = {"deathmatch", "1", CVAR_SERVERINFO};
cvar_t	randomclass = {"randomclass", "0", CVAR_SERVERINFO};
cvar_t	damageScale = {"damagescale", "1.0", CVAR_SERVERINFO};
cvar_t	shyRespawn = {"shyRespawn", "0", CVAR_SERVERINFO};
cvar_t	spartanPrint = {"spartanPrint", "1.0", CVAR_SERVERINFO};
cvar_t	meleeDamScale = {"meleeDamScale", "0.66666", CVAR_SERVERINFO};
cvar_t	manaScale = {"manascale", "1.0", CVAR_SERVERINFO};
cvar_t	tomeMode = {"tomemode", "0", CVAR_SERVERINFO};
cvar_t	tomeRespawn = {"tomerespawn", "0", CVAR_SERVERINFO};
cvar_t	w2Respawn = {"w2respawn", "0", CVAR_SERVERINFO};
cvar_t	altRespawn = {"altrespawn", "0", CVAR_SERVERINFO};
cvar_t	fixedLevel = {"fixedlevel", "0", CVAR_SERVERINFO};
cvar_t	autoItems = {"autoitems", "0", CVAR_SERVERINFO};
cvar_t	dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t	easyFourth = {"easyfourth", "0", CVAR_SERVERINFO};
cvar_t	patternRunner= {"patternrunner", "0", CVAR_SERVERINFO};
cvar_t	spawn = {"spawn", "0", CVAR_SERVERINFO};
cvar_t	hostname = {"hostname", "unnamed", CVAR_SERVERINFO};
cvar_t	sv_ce_scale = {"sv_ce_scale", "1", CVAR_ARCHIVE};
cvar_t	sv_ce_max_size = {"sv_ce_max_size", "0", CVAR_ARCHIVE};
cvar_t	noexit = {"noexit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
/* sys_unix.c's, sv_phys.c's, h2shared/pr_cmds.c's (sv_aim) and sv_move.c's
 * (sv_debugmovestep) */
cvar_t	sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
cvar_t	sv_maxvelocity = {"sv_maxvelocity", "2000", CVAR_NONE};
cvar_t	sv_gravity = {"sv_gravity", "800", CVAR_NONE};
cvar_t	sv_stopspeed = {"sv_stopspeed", "100", CVAR_NONE};
cvar_t	sv_maxspeed = {"sv_maxspeed", "360", CVAR_SERVERINFO};
cvar_t	sv_spectatormaxspeed = {"sv_spectatormaxspeed", "500", CVAR_NONE};
cvar_t	sv_accelerate = {"sv_accelerate", "10", CVAR_NONE};
cvar_t	sv_airaccelerate = {"sv_airaccelerate", "0.7", CVAR_NONE};
cvar_t	sv_wateraccelerate = {"sv_wateraccelerate", "10", CVAR_NONE};
cvar_t	sv_friction = {"sv_friction", "4", CVAR_NONE};
cvar_t	sv_waterfriction = {"sv_waterfriction", "4", CVAR_NONE};
cvar_t	sv_aim = {"sv_aim", "0.93", CVAR_NONE};
cvar_t	sv_debugmovestep = {"sv_debugmovestep", "0", CVAR_NONE};
/* sv_main_hw.rs's: timeout, zombietime, password, spectator_password,
 * rcon_password, filterban */
extern cvar_t	timeout, zombietime, password, spectator_password, rcon_password, filterban;

/* every cvar the init can name, for its index in the log */
static cvar_t *const	known_cvars[] = {
	&developer, &sys_nostdout, &rcon_password, &password, &spectator_password,
	&sv_mintic, &sv_maxtic, &deathmatch, &coop, &fraglimit, &timelimit,
	&teamplay, &samelevel, &maxclients, &maxspectators, &randomclass,
	&damageScale, &shyRespawn, &spartanPrint, &meleeDamScale, &manaScale,
	&tomeMode, &tomeRespawn, &w2Respawn, &altRespawn, &fixedLevel,
	&autoItems, &dmMode, &easyFourth, &patternRunner, &spawn, &hostname,
	&noexit, &sv_maxspeed, &skill, &timeout, &zombietime, &sv_maxvelocity,
	&sv_gravity, &sv_stopspeed, &sv_spectatormaxspeed, &sv_accelerate,
	&sv_airaccelerate, &sv_wateraccelerate, &sv_friction, &sv_waterfriction,
	&sv_aim, &sv_debugmovestep, &filterban, &allow_download,
	&allow_download_skins, &allow_download_models, &allow_download_sounds,
	&allow_download_maps, &sv_highchars, &sv_phs, &sv_namedistance,
	&sv_ce_scale, &sv_ce_max_size
};
#define NKNOWN	((int) (sizeof (known_cvars) / sizeof (known_cvars[0])))
static char	*known_strings[NKNOWN];

static quakeparms_t	parms;

#define MAXARGS		12
#define MAXACTS		256
#define NCB		6
#define CBVALMAX	80
#define LOGMAX		(1 << 20)
#define MAXREG		128

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };
static void (*const init_fn[NSIDES]) (void) = { c_SV_Init, f_SV_Init, SV_Init };
static int	side;

/* the hunk Memory_Init is handed, and what Hunk_AllocName returns */
static byte	fake_hunk[3][16];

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

static unsigned long long bits64 (double d)	{ uint64_t u; memcpy (&u, &d, sizeof (u)); return (unsigned long long) u; }

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES,
	O_PROTO_NONE, O_PROTO_25, O_PROTO_26, O_PROTO_100, O_PROTO_BAD, O_PROTO_LAST, O_PROTO_TWICE,
	O_PROTO_NULLS, O_PROTO_SWITCH,
	O_DEV_ON, O_DEV_OFF, O_DEV_TWICE,
	O_FATAL, O_FALLBACK, O_FALLBACK_SPAWNED, O_NO_FALLBACK, O_SV_ERROR, O_RETURNED,
	O_VERSION_REFUSED, O_HEAP_ODD,
	O_CALLBACK, O_CALLBACK_SET, O_CALLBACK_REFUSED, O_CALLBACK_STAR, O_BROADCAST,
	O_STUB_MUTATE,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases",
	"proto_none", "proto_25", "proto_26", "proto_100", "proto_bad", "proto_last", "proto_twice",
	"proto_nulls", "proto_switch",
	"dev_on", "dev_off", "dev_twice",
	"fatal", "fallback", "fallback_spawned", "no_fallback", "sv_error", "returned",
	"version_refused", "heap_odd",
	"callback", "callback_set", "callback_refused", "callback_star", "broadcast",
	"stub_mutate",
};
static long	outcomes[O_NUM];

static void count (int o)
{
	if (side == SIDE_C)
		outcomes[o]++;
}

/* --- the case ----------------------------------------------------------------- */

static struct
{
	int		argc;
	const char	*argv[MAXARGS + 1];
	int		dev;		/* -developer given */
	int		memsize, membase;
	double		realtime;
	int		protocol, hunklevel, initialized, lowmark;
	int		state;
	int		spawn_at;	/* which call brings a map up: see spawn_point */
	char		info[MAX_SERVERINFO_STRING];
	int		logsequence;
	double		logtime;
	byte		stale[64];
	int		acts[MAXACTS];
	uint32_t	params[MAXACTS];
	int		cb_pick[NCB];
	char		cb_value[NCB][CBVALMAX + 1];
} proto;

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.%\n\"\\*";

static const char *const	proto_good[] = { "25", "26", "100" };
static const char *const	proto_bad[] = {
	"0", "24", "27", "99", "101", "-1", "abc", "", "25x", " 26", "+100", "0x19",
	"4294967321", "2147483647", "-2147483648", "-protocol", "-developer", "1e2"
};
/* no "-port" or "-protocol" here: a NULL entry after either would be read
 * by atoi on both sides */
static const char *const	other_args[] = { "+map", "demo1", "-mem", "16", "-portx", "-PROTOCOL", "-developerx",
	"-Developer", "+exec", "x.cfg", "27500" };

static const int	memsizes[] = { 16 * 1024 * 1024, 0x2000000, 48 * 1024 * 1024 + 1, 1, 0, -1, INT_MAX, INT_MIN,
	123456789, 1048575, 1048576 * 3 / 2 };

static void add_arg (int *n, const char *a)
{
	if (*n < MAXARGS)
		proto.argv[(*n)++] = a;
}

static void gen_argv (void)
{
	int	n = 1, k;

	proto.argv[0] = "hwsv";
	if (chance (30))
		add_arg (&n, other_args[irand ((int) (sizeof (other_args) / sizeof (other_args[0])))]);
	switch (irand (10))
	{
	case 0: case 1:
		/* no -protocol */
		break;
	case 2: case 3: case 4:
		add_arg (&n, "-protocol");
		add_arg (&n, proto_good[irand (3)]);
		break;
	case 5: case 6:
		add_arg (&n, "-protocol");
		add_arg (&n, proto_bad[irand ((int) (sizeof (proto_bad) / sizeof (proto_bad[0])))]);
		break;
	case 7:
		/* -protocol twice: the first wins */
		add_arg (&n, "-protocol");
		add_arg (&n, chance (50) ? proto_good[irand (3)] : proto_bad[irand (6)]);
		add_arg (&n, "-protocol");
		add_arg (&n, chance (50) ? proto_good[irand (3)] : proto_bad[irand (6)]);
		break;
	case 8:
		/* NULL entries, which COM_CheckParm skips, before -protocol */
		proto.argv[n++] = NULL;
		if (chance (50))
			proto.argv[n++] = NULL;
		add_arg (&n, "-protocol");
		add_arg (&n, proto_good[irand (3)]);
		break;
	default:
		/* -protocol last, no value; placed at the end below */
		break;
	}
	proto.dev = 0;
	if (chance (50))
	{
		add_arg (&n, "-developer");
		proto.dev = 1;
		if (chance (15))
			add_arg (&n, "-developer");
	}
	if (chance (25))
	{
		add_arg (&n, "-port");
		add_arg (&n, chance (80) ? "27500" : "abc");
	}
	/* NULL entries only ever stand before -protocol: the word after it is
	 * read with atoi, which a NULL would crash on either side */
	while (n < MAXARGS - 1 && chance (15))
		add_arg (&n, other_args[irand ((int) (sizeof (other_args) / sizeof (other_args[0])))]);
	for (k = n; k <= MAXARGS; k++)
		proto.argv[k] = NULL;
	proto.argc = n;
}

static void gen_info (char *dst, int want)
{
	int	len = 0;

	dst[0] = 0;
	while (len < want)
	{
		char	key[24], val[48];
		int	kl = 1 + irand (8), vl = irand (24), j, add;

		for (j = 0; j < kl; j++)
			key[j] = "abcdefghijklmnopqrstuvwxyz"[irand (26)];
		key[kl] = 0;
		for (j = 0; j < vl; j++)
			val[j] = "abcdefghijklmnopqrstuvwxyz0123456789 ."[irand (38)];
		val[vl] = 0;
		add = 2 + kl + vl;
		if (len + add >= MAX_SERVERINFO_STRING)
			break;
		len += sprintf (dst + len, "\\%s\\%s", key, val);
	}
}

static void gen_case (void)
{
	int	k, j;

	memset (&proto, 0, sizeof (proto));
	gen_argv ();
	/* -protocol last, with no value (this and the developer arm can stack) */
	if (chance (8) && proto.argc < MAXARGS)
		proto.argv[proto.argc++] = "-protocol";
	else if (chance (5) && proto.argc < MAXARGS)
	{
		proto.argv[proto.argc++] = "-developer";
		proto.dev = 1;
	}

	proto.memsize = chance (80) ? memsizes[irand (3)] : memsizes[irand ((int) (sizeof (memsizes) / sizeof (memsizes[0])))];
	proto.membase = irand (3);
	proto.realtime = (double) irand (2000000) + (double) rnd () / 4294967296.0;
	if (chance (3))
	{
		static const double	odd[] = { NAN, -NAN, INFINITY, -INFINITY, 0.0, -0.0, DBL_MAX };

		proto.realtime = odd[irand (7)];
	}
	proto.protocol = chance (50) ? 0 : (int) rnd ();
	proto.hunklevel = (int) rnd ();
	proto.initialized = chance (50) ? 0 : (int) (rnd () & 7);
	proto.lowmark = chance (80) ? irand (1 << 24) : (int) rnd ();
	switch (irand (8))
	{
	case 0: case 1: case 2: case 3: proto.state = ss_dead; break;
	case 4: case 5: proto.state = ss_active; break;
	case 6: proto.state = ss_loading; break;
	default: proto.state = (int) (rnd () & 0xff); break;
	}
	/* 1: server.cfg's Cbuf_Execute maps, 2: the command line's (+map),
	 * 3: the "map demo1" fallback succeeds; else no map comes up */
	proto.spawn_at = irand (6);
	switch (irand (6))
	{
	case 0: proto.info[0] = 0; break;
	case 1: gen_info (proto.info, MAX_SERVERINFO_STRING - 1 - irand (20)); break;	/* too full for *version */
	case 2: gen_info (proto.info, MAX_SERVERINFO_STRING - 14 - irand (6)); break;	/* about the edge */
	default: gen_info (proto.info, irand (200)); break;
	}
	if (chance (15))
	{
		/* an old *version already there, to be replaced */
		size_t	l = strlen (proto.info);

		if (l + 16 < sizeof (proto.info))
			strcpy (proto.info + l, "\\*version\\0.11");
	}
	proto.logsequence = (int) rnd ();
	proto.logtime = (double) rnd ();
	for (k = 0; k < (int) sizeof (proto.stale); k++)
		proto.stale[k] = (byte) rnd ();

	for (k = 0; k < MAXACTS; k++)
	{
		proto.acts[k] = chance (93) ? 0 : 1 + irand (12);
		proto.params[k] = rnd ();
	}
	for (k = 0; k < NCB; k++)
	{
		int	l;

		proto.cb_pick[k] = (int) (rnd () & 0x7fffffff);
		switch (irand (6))
		{
		case 0: l = 0; break;
		case 1: l = CBVALMAX; break;
		case 2: l = 60 + irand (10); break;	/* about Info_SetValueForKey's 64 */
		default: l = irand (12); break;
		}
		for (j = 0; j < l; j++)
			proto.cb_value[k][j] = printable[irand ((int) sizeof (printable) - 1)];
		proto.cb_value[k][l] = 0;
	}
}

/* --- the engine functions the port and the C call ----------------------------- */

static int	act_next;
static int	act_param;
static int	in_init, fallback_called, cbuf_executes;

/* the map coming up, as the case says, at the call it names */
static void spawn_point (int at)
{
	if (proto.spawn_at == at)
		sv.state = ss_active;
}
static int	hunk_lowmark;

static int next_act (void)
{
	int	a = 0;

	if (act_next < MAXACTS)
	{
		a = proto.acts[act_next];
		act_param = (int) (proto.params[act_next] & 0x7fffffff);
	}
	act_next++;
	if (a)
		count (O_STUB_MUTATE);
	return a;
}

static const char *const	alt_info[] = { "", "\\hostname\\x", "\\*version\\9.99\\maxclients\\8" };

/* a callee's change to what the code reads after it */
static void stub_act (int a)
{
	switch (a)
	{
	case 0: break;
	case 1:	/* only shorter: past the real arguments argv holds NULLs */
		host_parms->argc = act_param % (host_parms->argc + 1);
		break;
	case 2:
		sv.state = (server_state_t) (act_param % 3);
		break;
	case 3:
		host_parms->memsize = memsizes[act_param % (int) (sizeof (memsizes) / sizeof (memsizes[0]))];
		break;
	case 4:
		host_parms->membase = fake_hunk[act_param % 3];
		break;
	case 5:
		realtime = (act_param & 0x100) ? NAN : (double) act_param / 7.0;
		break;
	case 6:
		/* the stubs draw nothing from the generator, so the three sides do
		 * the same: a full string is a fixed pattern of the param's length */
		if (act_param & 0x10)
		{
			int	len = MAX_SERVERINFO_STRING - 1 - (act_param >> 8) % 8, k;

			for (k = 0; k < len; k++)
				svs.info[k] = k % 6 == 0 ? '\\' : 'a' + (k + act_param) % 26;
			svs.info[len] = 0;
		}
		else
			strcpy (svs.info, alt_info[act_param % 3]);
		break;
	case 7:
		sv_protocol = act_param;
		break;
	case 8:
		memset (localmodels[act_param % MAX_MODELS], 0x30 + (act_param >> 12) % 64, sizeof (localmodels[0]));
		break;
	case 9:
		svs.logsequence = act_param;
		svs.logtime = (double) act_param;
		svs.log[act_param & 1].cursize = act_param >> 4;
		svs.log[act_param & 1].allowoverflow = 0;
		break;
	case 10:
		host_hunklevel = act_param;
		host_initialized = (qboolean) (act_param & 3);
		break;
	case 11:
		hunk_lowmark = act_param;
		break;
	default:
		/* an argument rewritten in place (argv is the side's own copy):
		 * never one standing before a NULL entry, which atoi would read */
		if (host_parms->argc > 1)
		{
			static const char *const	words[] = { "-protocol", "26", "100", "-developer", "-port", "27501", "x" };
			int	k = 1 + act_param % (host_parms->argc - 1);

			if (k + 1 >= host_parms->argc || host_parms->argv[k + 1])
				host_parms->argv[k] = (char *) words[(act_param >> 8) % 7];
		}
		break;
	}
}

static void stub (void)
{
	stub_act (next_act ());
}

static int known_index (const cvar_t *var)
{
	int	k;

	for (k = 0; k < NKNOWN; k++)
		if (known_cvars[k] == var)
			return k;
	return -1;
}

/* a cvar no engine code has, named as a star key */
static cvar_t	star_cvar = {"*star", "", CVAR_SERVERINFO};

/* the callbacks each side registered, in order */
static cvarcallback_t	cb_seen[NSIDES][8];
static int		ncb_seen[NSIDES];
static cvar_t		*reg_var[NSIDES][MAXREG];
static cvarcallback_t	reg_cb[NSIDES][MAXREG];
static int		nreg[NSIDES];

void SV_DebugMoveStep_Changed (cvar_t *var)
{
	logf_ ("MOVESTEP %d\n", known_index (var));
}

static int cb_class (cvarcallback_t cb)
{
	int	k;

	if (!cb)
		return -1;
	if (cb == SV_DebugMoveStep_Changed)
		return -2;
	for (k = 0; k < ncb_seen[side]; k++)
		if (cb_seen[side][k] == cb)
			return k;
	if (ncb_seen[side] < 8)
		cb_seen[side][ncb_seen[side]++] = cb;
	return k;
}

void Cvar_RegisterVariable (cvar_t *var)
{
	logf_ ("REGISTER %d \"%s\"\n", known_index (var), var->name);
	stub ();
}

void Cvar_SetCallback (cvar_t *var, cvarcallback_t func)
{
	logf_ ("SETCALLBACK %d \"%s\" %d\n", known_index (var), var->name, cb_class (func));
	if (nreg[side] < MAXREG)
	{
		reg_var[side][nreg[side]] = var;
		reg_cb[side][nreg[side]] = func;
		nreg[side]++;
	}
	stub ();
}

void Cvar_Set (const char *var_name, const char *value)
{
	logf_ ("CVARSET \"%s\" \"%s\"\n", var_name, value);
	stub ();
}

void Cvar_LockVar (const char *var_name)
{
	logf_ ("LOCKVAR \"%s\"\n", var_name);
	stub ();
}

void Cvar_UnlockAll (void)
{
	logf_ ("UNLOCKALL\n");
	stub ();
}

/* info_str.rs reads sv_highchars through the cvar table */
cvar_t *Cvar_FindVar (const char *var_name)
{
	if (!strcmp (var_name, "sv_highchars"))
		return &sv_highchars;
	fprintf (stderr, "harness bug: Cvar_FindVar (%s)\n", var_name);
	abort ();
}

void Cmd_AddCommand (const char *cmd_name, xcommand_t function)
{
	const char	*which = function == SV_AddIP_f ? "SV_AddIP_f" : function == SV_RemoveIP_f ? "SV_RemoveIP_f"
			: function == SV_ListIP_f ? "SV_ListIP_f" : function == SV_WriteIP_f ? "SV_WriteIP_f"
			: function ? "other" : "NULL";

	logf_ ("ADDCOMMAND \"%s\" %s\n", cmd_name, which);
	stub ();
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u \"%s\" -> \"", flags, fmt);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("\"\n");
	if (in_init && (strstr (fmt, "exceeded") || strstr (fmt, "Can't use")))
		count (O_VERSION_REFUSED);
	stub ();
}

/* common.c's, over the harness's command line */
int COM_CheckParm (const char *parm)
{
	int	i, r = 0;

	for (i = 1; i < host_parms->argc; i++)
	{
		if (!host_parms->argv[i])
			continue;
		if (!strcmp (parm, host_parms->argv[i]))
		{
			r = i;
			break;
		}
	}
	logf_ ("CHECKPARM \"%s\" -> %d (argc %d)\n", parm, r, host_parms->argc);
	stub ();
	return r;
}

static jmp_buf	fatal_jmp;

static void log_error (int kind, const char *error, va_list ap)
{
	logf_ ("FATAL %s \"%s\" -> \"", kind == 1 ? "Sys_Error" : "SV_Error", error);
	logv (error, ap);
	logf_ ("\"\n");
	count (kind == 1 ? O_FATAL : O_SV_ERROR);
}

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
extern int SV_TryInit (void);
static int init_error;

void VM_RecordSysError (const char *error, ...)
{
	va_list ap;
	if (init_error)
		abort ();
	va_start (ap, error);
	log_error (init_error = 1, error, ap);
	va_end (ap);
}

void VM_RecordHostError (const char *error, ...)
{
	va_list ap;
	if (init_error)
		abort ();
	va_start (ap, error);
	log_error (init_error = 2, error, ap);
	va_end (ap);
	fault_at (error, loglen[side]);
}
#endif

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;

	va_start (ap, error);
	log_error (1, error, ap);
	va_end (ap);
	longjmp (fatal_jmp, 1);
}

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	va_list	ap;

	va_start (ap, error);
	log_error (2, error, ap);
	va_end (ap);
	longjmp (fatal_jmp, 2);
}

static int fake_id (const void *p)
{
	int	k;

	for (k = 0; k < 3; k++)
		if (p == fake_hunk[k])
			return k;
	return p ? -2 : -1;
}

void Memory_Init (void *buf, int size)
{
	logf_ ("MEMORY_INIT %d %d\n", fake_id (buf), size);
	stub ();
}

#define LOGCALL(fn, label)	void fn (void) { logf_ (label "\n"); stub (); }
LOGCALL (HuffInit, "HUFFINIT")
LOGCALL (Cbuf_Init, "CBUF_INIT")
LOGCALL (Cmd_Init, "CMD_INIT")
LOGCALL (COM_Init, "COM_INIT")
LOGCALL (FS_Init, "FS_INIT")
LOGCALL (PR_Init, "PR_INIT")
LOGCALL (Mod_Init, "MOD_INIT")
LOGCALL (Pmove_Init, "PMOVE_INIT")
LOGCALL (SV_InitOperatorCommands, "SV_INITOPERATORCOMMANDS")
LOGCALL (SV_UserInit, "SV_USERINIT")
LOGCALL (Netchan_Init, "NETCHAN_INIT")

void Cbuf_Execute (void)
{
	logf_ ("CBUF_EXECUTE state %d\n", sv.state);
	spawn_point (++cbuf_executes);
	stub ();
}

void Cmd_StuffCmds_f (void)
{
	logf_ ("STUFFCMDS\n");
	stub ();
}

void Cbuf_InsertText (const char *text)
{
	logf_ ("CBUF_INSERT \"%s\"\n", text);
	stub ();
}

void Cmd_ExecuteString (const char *text, cmd_source_t src)
{
	logf_ ("EXECUTESTRING \"%s\" %d\n", text, (int) src);
	count (O_FALLBACK);
	fallback_called = 1;
	spawn_point (3);
	stub ();
	if (sv.state != ss_dead)
		count (O_FALLBACK_SPAWNED);
}

void *Hunk_AllocName (int size, const char *name)
{
	logf_ ("HUNK_ALLOCNAME %d \"%s\"\n", size, name);
	stub ();
	return fake_hunk[2];
}

int Hunk_LowMark (void)
{
	int	r = hunk_lowmark;

	logf_ ("HUNK_LOWMARK -> %d\n", r);
	stub ();
	return r;
}

void NET_Init (int port)
{
	logf_ ("NET_INIT %d\n", port);
	stub ();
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
	stub ();
	return b;
}

void SV_BroadcastCommand (const char *fmt, ...)
{
	va_list	ap;

	logf_ ("BROADCAST \"%s\" -> \"", fmt);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("\"\n");
	count (O_BROADCAST);
	stub ();
}

/* never reached: what the four packet-filter commands call, which the link
 * keeps because SV_InitLocal registers them by address */
const char *Cmd_Argv (int arg) { (void) arg; fprintf (stderr, "harness bug: Cmd_Argv\n"); abort (); }
char *FS_MakePath (int base, int *error, const char *path)
{
	(void) base; (void) error; (void) path;
	fprintf (stderr, "harness bug: FS_MakePath\n");
	abort ();
}
FILE *Sys_fopen (const char *path, const char *mode)
{
	(void) path; (void) mode;
	fprintf (stderr, "harness bug: Sys_fopen\n");
	abort ();
}

/* --- one side ------------------------------------------------------------------ */

static const char	*side_argv[MAXARGS + 1];

static void seed (void)
{
	int	k;

	parms.argc = proto.argc;
	memcpy (side_argv, proto.argv, sizeof (side_argv));
	/* a word past the end, where the engine's argv holds NULL: correct
	 * code never reads it, and a port that did (-protocol taken when last)
	 * shows as a difference in the log rather than a crash in atoi */
	side_argv[proto.argc] = "7";
	parms.argv = (char **) side_argv;
	parms.membase = fake_hunk[proto.membase];
	parms.memsize = proto.memsize;
	host_parms = &parms;
	realtime = proto.realtime;
	sv_protocol = proto.protocol;
	host_hunklevel = proto.hunklevel;
	host_initialized = (qboolean) proto.initialized;
	hunk_lowmark = proto.lowmark;
	sv.state = (server_state_t) proto.state;

	memcpy (svs.info, proto.info, sizeof (svs.info));
	svs.logsequence = proto.logsequence;
	svs.logtime = proto.logtime;
	for (k = 0; k < 2; k++)
	{
		memset (&svs.log[k], 0x5a + k, sizeof (svs.log[k]));
		memcpy (svs.log_buf[k], proto.stale, sizeof (proto.stale));
	}
	svs.last_heartbeat = 0.5;
	for (k = 0; k < MAX_MODELS; k++)
		memcpy (localmodels[k], proto.stale + (k & 7) * 8, sizeof (localmodels[k]));
	for (k = 0; k < NKNOWN; k++)
		known_cvars[k]->string = known_strings[k];

	ncb_seen[side] = 0;
	nreg[side] = 0;
	act_next = 0;
}

static void snap (const char *when)
{
	int	k;

	logf_ ("== %s: protocol %d hunklevel %d initialized %d state %d argc %d memsize %d membase %d realtime %016llx\n",
		when, sv_protocol, host_hunklevel, (int) host_initialized, (int) sv.state, host_parms->argc,
		host_parms->memsize, fake_id (host_parms->membase), bits64 (realtime));
	logf_ ("  info \"%s\"\n  logsequence %d logtime %016llx last_heartbeat %016llx\n",
		svs.info, svs.logsequence, bits64 (svs.logtime), bits64 (svs.last_heartbeat));
	for (k = 0; k < 2; k++)
	{
		const sizebuf_t	*b = &svs.log[k];

		logf_ ("  log%d allow %d over %d data %s maxsize %d cursize %d name %s\n", k, b->allowoverflow,
			b->overflowed, (const byte *) b->data == svs.log_buf[k] ? "log_buf" : "other", b->maxsize,
			b->cursize, b->name ? "set" : "NULL");
	}
	logf_ ("  localmodels %016llx \"%.8s\" \"%.8s\" \"%.8s\"\n", (unsigned long long) fnv (localmodels, sizeof (localmodels)),
		localmodels[0], localmodels[10], localmodels[MAX_MODELS - 1]);
}

static int		svs_check;
static server_static_t	svs_saved;
static int		whole_svs_differs;

static void run_side (int s)
{
	int		k, n;
	volatile int	fatal = 0;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	seed ();

	in_init = 1;
	fallback_called = 0;
	cbuf_executes = 0;
#ifdef VM_CALLBACKS
	if (s == SIDE_RUST) {
		init_error = 0;
		int status = SV_TryInit ();
		if (!!status != !!init_error)
			abort ();
		fatal = init_error;
		if (!fatal)
			count (O_RETURNED);
	} else
#endif
	switch (setjmp (fatal_jmp))
	{
	case 0:
		init_fn[s] ();
		count (O_RETURNED);
		break;
	case 1:
		fatal = 1;	/* Sys_Error */
		break;
	default:
		fatal = 2;	/* SV_Error */
		break;
	}
	in_init = 0;
	if (fatal != 1 && !fallback_called)
		count (O_NO_FALLBACK);
	snap ("after SV_Init");

	/* the callbacks, as Cvar_Set would call them */
	n = nreg[s];
	for (k = 0; k < NCB && n > 0; k++)
	{
		int		r = proto.cb_pick[k] % n;
		cvar_t		*var = reg_var[s][r];
		cvarcallback_t	cb = reg_cb[s][r];
		char		before[MAX_SERVERINFO_STRING];

		if (!cb)
			continue;
		/* now and then a cvar named as a star key, which no engine cvar
		 * is: the callback must refuse it as Info_SetValueForKey does */
		if (!(proto.cb_pick[k] & 0x700))
		{
			var = &star_cvar;
			count (O_CALLBACK_STAR);
		}
		var->string = proto.cb_value[k];
		logf_ ("-- callback %d on %d \"%s\" = \"%s\"\n", cb_class (cb), known_index (var), var->name, var->string);
		count (O_CALLBACK);
		memcpy (before, svs.info, sizeof (before));
		if (!setjmp (fatal_jmp))
			cb (var);
		count (memcmp (before, svs.info, sizeof (before)) ? O_CALLBACK_SET : O_CALLBACK_REFUSED);
		logf_ ("  info \"%s\"\n", svs.info);
	}

	if (s == SIDE_C && svs_check)
		memcpy (&svs_saved, &svs, sizeof (svs));
	else if (s == SIDE_RUST)
		whole_svs_differs = svs_check && memcmp (&svs_saved, &svs, sizeof (svs)) != 0;
}

static int same_log (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

/* --- main --------------------------------------------------------------------- */

static void diag (long i)
{
	const char	*p = logs[SIDE_C], *q = logs[SIDE_F];

	while (*p && *q)
	{
		size_t	pn = strcspn (p, "\n"), qn = strcspn (q, "\n");

		if (pn != qn || memcmp (p, q, pn))
		{
			printf ("DIAG case #%ld: the -ffast-math C differs:\n  C: %.*s\n  F: %.*s\n", i, (int) pn, p, (int) qn, q);
			return;
		}
		p += pn + (p[pn] != 0);
		q += qn + (q[qn] != 0);
	}
	printf ("DIAG case #%ld: the -ffast-math C's log is longer or shorter\n", i);
}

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

/* the outcomes the case's command line asks for, before any stub moves it */
static void count_case (void)
{
	int	k, at = 0, seen = 0, nulls = 0, dev = 0;

	for (k = 1; k < proto.argc; k++)
	{
		if (!proto.argv[k])
		{
			nulls++;
			continue;
		}
		if (!strcmp (proto.argv[k], "-protocol") && !seen++)
			at = k;
		if (!strcmp (proto.argv[k], "-developer"))
			dev++;
	}
	if (!at)
		count (O_PROTO_NONE);
	else if (at == proto.argc - 1)
		count (O_PROTO_LAST);
	else
	{
		const char	*v = proto.argv[at + 1];

		if (!strcmp (v, "25"))
			count (O_PROTO_25);
		else if (!strcmp (v, "26"))
			count (O_PROTO_26);
		else if (!strcmp (v, "100"))
			count (O_PROTO_100);
		else
			count (O_PROTO_BAD);
		if (v[0] == '-')
			count (O_PROTO_SWITCH);
	}
	if (seen > 1)
		count (O_PROTO_TWICE);
	if (at && nulls)
		count (O_PROTO_NULLS);
	count (dev ? O_DEV_ON : O_DEV_OFF);
	if (dev > 1)
		count (O_DEV_TWICE);
	if (proto.memsize <= 0 || proto.memsize == INT_MAX)
		count (O_HEAP_ODD);
}

#ifdef VM_CALLBACKS

int Cbuf_TryExecute (void)
{
	Cbuf_Execute ();
	return fault_at (cbuf_executes == 1 ? "server.cfg" : "+map", loglen[side]);
}

int Cmd_TryExecuteString (const char *text, cmd_source_t src)
{
	Cmd_ExecuteString (text, src);
	if (strcmp (text, "map demo1") || src != src_command)
		abort ();
	return fault_at ("map demo1", loglen[side]);
}

static void check_failures (void)
{
	static const char *const faults[] = { "server.cfg", "+map", "map demo1", "Couldn't spawn a server" };
	memset (&proto, 0, sizeof proto);
	proto.argc = 1;
	proto.argv[0] = "hwsv";
	proto.memsize = memsizes[0];
	side = SIDE_RUST;
	for (size_t i = 0; i < sizeof faults / sizeof faults[0]; i++) {
		loglen[side] = fallback_called = cbuf_executes = 0;
		seed ();
		in_init = 1;
		init_error = 0;
		fault_target = faults[i];
		int status = SV_TryInit ();
		in_init = 0;
		if (init_error != (i == 3 ? 2 : 0) || fallback_called != (i >= 2) || cbuf_executes != (i ? 2 : 1))
			abort ();
		check_cancelled (status, loglen[side]);
	}
}
#endif

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0;
	long	listed = 0;
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;
	const sv_main_hw_init_facts_t	*g = &SvMainHw_InitFacts;
	static const char	stamp[] = "Exe: " __TIME__ " " __DATE__ "\n";

	for (j = 0; j < NKNOWN; j++)
		known_strings[j] = (char *) known_cvars[j]->string;

	host_parms = &parms;
	parms.argc = 3;
	parms.argv = argv;
	parms.membase = fake_hunk[1];
	parms.memsize = 4242;
	if (g->localmodel_size != sizeof (localmodels[0]) || g->engine_version != ENGINE_VERSION
	 || g->max_models != MAX_MODELS || g->ss_dead != ss_dead || g->print_termonly != _PRINT_TERMONLY
	 || g->developer != &developer || g->sys_nostdout != &sys_nostdout || g->rcon_password != &rcon_password
	 || g->password != &password || g->spectator_password != &spectator_password
	 || g->sv_mintic != &sv_mintic || g->sv_maxtic != &sv_maxtic || g->deathmatch != &deathmatch
	 || g->coop != &coop || g->fraglimit != &fraglimit || g->timelimit != &timelimit
	 || g->teamplay != &teamplay || g->samelevel != &samelevel || g->maxclients != &maxclients
	 || g->maxspectators != &maxspectators || g->randomclass != &randomclass
	 || g->damagescale != &damageScale || g->shyrespawn != &shyRespawn || g->spartanprint != &spartanPrint
	 || g->meleedamscale != &meleeDamScale || g->manascale != &manaScale || g->tomemode != &tomeMode
	 || g->tomerespawn != &tomeRespawn || g->w2respawn != &w2Respawn || g->altrespawn != &altRespawn
	 || g->fixedlevel != &fixedLevel || g->autoitems != &autoItems || g->dmmode != &dmMode
	 || g->easyfourth != &easyFourth || g->patternrunner != &patternRunner || g->spawn != &spawn
	 || g->hostname != &hostname || g->noexit != &noexit || g->sv_maxspeed != &sv_maxspeed
	 || g->skill != &skill || g->timeout != &timeout || g->zombietime != &zombietime
	 || g->sv_maxvelocity != &sv_maxvelocity || g->sv_gravity != &sv_gravity
	 || g->sv_stopspeed != &sv_stopspeed || g->sv_spectatormaxspeed != &sv_spectatormaxspeed
	 || g->sv_accelerate != &sv_accelerate || g->sv_airaccelerate != &sv_airaccelerate
	 || g->sv_wateraccelerate != &sv_wateraccelerate || g->sv_friction != &sv_friction
	 || g->sv_waterfriction != &sv_waterfriction || g->sv_aim != &sv_aim
	 || g->sv_debugmovestep != &sv_debugmovestep || g->filterban != &filterban
	 || g->allow_download != &allow_download || g->allow_download_skins != &allow_download_skins
	 || g->allow_download_models != &allow_download_models
	 || g->allow_download_sounds != &allow_download_sounds
	 || g->allow_download_maps != &allow_download_maps || g->sv_highchars != &sv_highchars
	 || g->sv_phs != &sv_phs || g->sv_namedistance != &sv_namedistance
	 || g->sv_ce_scale != &sv_ce_scale || g->sv_ce_max_size != &sv_ce_max_size
	 || SvMainHwInitFacts_sizeof () != sizeof (sv_main_hw_init_facts_t)
	 || SvMainHwInitFacts_offsetof_engine_version () != offsetof (sv_main_hw_init_facts_t, engine_version)
	 || SvMainHwInitFacts_offsetof_print_termonly () != offsetof (sv_main_hw_init_facts_t, print_termonly)
	 || SvMainHwInitFacts_offsetof_developer () != offsetof (sv_main_hw_init_facts_t, developer)
	 || SvMainHwInitFacts_offsetof_sv_ce_max_size () != offsetof (sv_main_hw_init_facts_t, sv_ce_max_size)
	 || h->svs_info != offsetof (server_static_t, info) || h->svs_logsequence != offsetof (server_static_t, logsequence)
	 || h->svs_logtime != offsetof (server_static_t, logtime) || h->svs_log != offsetof (server_static_t, log)
	 || h->svs_log_buf != offsetof (server_static_t, log_buf) || h->sizebuf_size != sizeof (sizebuf_t)
	 || h->log_buf_size != sizeof (svs.log_buf[0]) || h->max_serverinfo_string != MAX_SERVERINFO_STRING
	 || h->src_command != src_command || h->print_normal != _PRINT_NORMAL
	 || h->protocol_version != PROTOCOL_VERSION || h->protocol_version_ext != PROTOCOL_VERSION_EXT
	 || h->protocol_version_hexenwail_1 != PROTOCOL_VERSION_HEXENWAIL_1
	 || SvMainHw_LocalModels () != localmodels[0] || SvMainHw_ProtocolAddr () != &sv_protocol
	 || SvMainHw_MemBase () != fake_hunk[1] || SvMainHw_MemSize () != 4242
	 || SvMainHw_HostHunkLevel () != &host_hunklevel || (void *) SvMainHw_HostInitialized () != (void *) &host_initialized
	 || (sv.state = ss_loading, SvMainHw_SvState () != ss_loading)
	 || strcmp (SvMainHw_ExeStamp (), stamp) || SvMainHw_Svs () != (unsigned char *) &svs)
	{
		printf ("sv_main_hw differential harness (i2): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: server_static_t, the two facts tables, the %d cvars, the constants and the accessors agree; the build stamp is \"%.*s\"\n",
		NKNOWN, (int) strlen (stamp) - 1, stamp);

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x6a09e667f3bcc908ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_case ();
		svs_check = i % 13 == 0;
		outcomes[O_CASES]++;
		side = SIDE_C;
		count_case ();

		run_side (SIDE_C);
		run_side (SIDE_F);
		if (!same_log (SIDE_C, SIDE_F))
		{
			fm++;
			if (getenv ("HARNESS_DIAG") && listed++ < 8)
				diag (i);
		}
		run_side (SIDE_RUST);

		if (!same_log (SIDE_C, SIDE_RUST))
			mismatch (i, "the call log");
		else if (whole_svs_differs)
			mismatch (i, "svs");

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases\n", fm, i);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (i2): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
#ifdef VM_CALLBACKS
	check_failures ();
#endif
	printf ("sv_main_hw differential harness (i2): PASS (%ld cases, byte for byte: every console line with its flags and format, every COM_CheckParm, Sys_Error and SV_Error, every subsystem init, hunk call, cvar registration, callback, lock, set and unlock, command registration, command buffer call, va and broadcast, in order with their arguments; and after SV_Init sv_protocol, host_hunklevel, host_initialized, sv.state, svs.info, the fraglog fields and buffers, svs.last_heartbeat and all of localmodels; after up to %d serverinfo callbacks svs.info again; all of svs in one case in 13)\n", i, NCB);
	return 0;
}
