/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * init_harness.c -- differential harness for engine/rust/src/sv_main_init.rs
 * (#469 slice F): SV_Init, SV_Protocol_f, Max_Edicts_f, SV_Edicts and
 * Sv_Edicts_f, against their C original (sv_main_init_h2.c, through
 * c_ref_init.c, every function renamed c_*).
 *
 * Every case builds the same starting state twice, from one seed, and runs
 * the C side on one copy and the Rust side on the other.  Each side's result
 * is a byte string: the call log, then the state afterwards.  The two must be
 * equal, byte for byte.
 *
 *   The call log: every engine call either side makes, in order, with its
 *   arguments -- Cvar_RegisterVariable and Cvar_SetCallback (cvars by name,
 *   callbacks as Host_Callback_Notify, SV_DebugMoveStep_Changed or "own"),
 *   Cvar_SetValueROM, SV_UserInit, Cmd_AddCommand, Cmd_Argc and Cmd_Argv,
 *   COM_CheckParm and its answer, SV_ProtocolName, CON_Printf (flags and the
 *   formatted text), Sys_Error and Host_Error (the formatted text),
 *   FS_MakePath, Sys_fopen and EDICT_NUM (pr_edict.c's, bounded by
 *   sv_max_edicts).  PR_GetString is counted, not logged: the C evaluates the
 *   five in one fprintf call in an unspecified order (see sv_main_init.rs),
 *   and it is a pure lookup, so only the number of calls is observable.
 *
 *   The state: sv_protocol, sv_protocol_userset, sv_kingofhill; all of
 *   localmodels, which starts as random bytes so a byte the C's sprintf
 *   leaves alone must be left alone; the bytes SV_Edicts wrote to its file,
 *   or that it opened none; and FNV-1a hashes of sv, the edict arena,
 *   pr_functions, host_parms and argv, and every cvar object, so a stray
 *   write anywhere shows.
 *
 * Neither side keeps state of its own between calls (no statics in the C,
 * none in the Rust), and every global they touch is rebuilt by setup() for
 * each side of each case, so the two run in one process, one after the
 * other.  Sys_Error is noreturn: the recorder logs it and longjmps back to
 * the case; neither side's frame holds anything that needs unwinding.
 *
 * The commands and the callback are not called by name: SV_Init registers
 * them, so the harness runs each side's SV_Init once first and calls the
 * pointers that side registered for "sv_protocol", "sv_edicts" and
 * max_edicts.  The C side's must be c_SV_Protocol_f, c_Sv_Edicts_f and
 * c_Max_Edicts_f (checked); the Rust side's are its private functions.
 *
 * Output: one "outcomes:" line per case kind, and
 * "sv_main_init differential harness (h2): PASS (N cases, ...)".
 */

#define _GNU_SOURCE	/* memmem */
#include "quakedef.h"
#include "sv_main_target.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- the C original, renamed (c_ref_init.c) ------------------------------- */

void	c_SV_Init (void);
void	c_SV_Edicts (const char *Name);
void	c_SV_Protocol_f (void);
void	c_Sv_Edicts_f (void);
void	c_Max_Edicts_f (cvar_t *var);

/* ---- the Rust ------------------------------------------------------------- */

void	SV_Init (void);
void	SV_Edicts (const char *Name);

/* COM_CheckParm, verbatim from common.c (run_init_harness.sh extracts it) */
int	real_COM_CheckParm (const char *parm);

/* ---- the engine state both sides read and write --------------------------- */

server_t	sv;
server_static_t	svs;
int		sv_protocol;
qboolean	sv_protocol_userset;
int		sv_kingofhill;
char		localmodels[MAX_MODELS][8];
quakeparms_t	*host_parms;
dfunction_t	*pr_functions;
int		pr_edict_size;
int		sv_max_edicts;

#define CV(n)	cvar_t n = { #n, "0", CVAR_NONE };
CV(sv_maxvelocity) CV(sv_gravity) CV(sv_friction) CV(sv_edgefriction)
CV(sv_stopspeed) CV(sv_maxspeed) CV(sv_accelerate) CV(sv_altnoclip)
CV(sv_idealpitchscale) CV(sv_idealrollscale) CV(sv_aim) CV(sv_nostep)
CV(sv_walkpitch) CV(sv_gameplayfix_elevators) CV(sv_freezenonclients)
CV(max_edicts) CV(sv_maxdatagram) CV(sv_cheats) CV(sv_gameplayfix_random)
CV(pr_checkextension) CV(hexenwail_version) CV(sv_flypitch)
CV(sv_debugmovestep) CV(sv_sound_distance) CV(sv_update_player)
CV(sv_update_monsters) CV(sv_update_missiles) CV(sv_update_misc)
CV(sv_netsort) CV(sv_ce_scale) CV(sv_ce_max_size)
#undef CV

static cvar_t *const all_cvars[] = {
	&sv_maxvelocity, &sv_gravity, &sv_friction, &sv_edgefriction,
	&sv_stopspeed, &sv_maxspeed, &sv_accelerate, &sv_altnoclip,
	&sv_idealpitchscale, &sv_idealrollscale, &sv_aim, &sv_nostep,
	&sv_walkpitch, &sv_gameplayfix_elevators, &sv_freezenonclients,
	&max_edicts, &sv_maxdatagram, &sv_cheats, &sv_gameplayfix_random,
	&pr_checkextension, &hexenwail_version, &sv_flypitch,
	&sv_debugmovestep, &sv_sound_distance, &sv_update_player,
	&sv_update_monsters, &sv_update_missiles, &sv_update_misc,
	&sv_netsort, &sv_ce_scale, &sv_ce_max_size
};
#define NUM_CVARS	((int)(sizeof (all_cvars) / sizeof (all_cvars[0])))

/* ---- the result buffer ---------------------------------------------------- */

typedef struct
{
	char	*buf;
	size_t	len, cap;
} out_t;

static out_t	*cur_out;

static void out_bytes (const void *p, size_t n)
{
	out_t *o = cur_out;
	if (o->len + n > o->cap)
	{
		while (o->len + n > o->cap)
			o->cap = o->cap ? o->cap * 2 : 65536;
		o->buf = (char *) realloc (o->buf, o->cap);
		if (!o->buf)
		{
			fprintf (stderr, "harness bug: out of memory\n");
			exit (2);
		}
	}
	memcpy (o->buf + o->len, p, n);
	o->len += n;
}

static void logf_ (const char *fmt, ...) FUNC_PRINTF(1,2);
static void logf_ (const char *fmt, ...)
{
	char	line[4096];
	va_list	ap;
	int	n;

	va_start (ap, fmt);
	n = vsnprintf (line, sizeof (line), fmt, ap);
	va_end (ap);
	if (n < 0)
		n = 0;
	if (n >= (int) sizeof (line))
		n = sizeof (line) - 1;
	out_bytes (line, (size_t) n);
	out_bytes ("\n", 1);
}

static uint64_t fnv (const void *p, size_t n)
{
	const unsigned char *b = (const unsigned char *) p;
	uint64_t h = 1469598103934665603ull;
	while (n--)
	{
		h ^= *b++;
		h *= 1099511628211ull;
	}
	return h;
}

/* ---- deterministic random ------------------------------------------------- */

static uint64_t	rng_state;

static uint32_t rnd (void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return (uint32_t) (rng_state >> 16);
}

static int rnd_below (int n)
{
	return n > 0 ? (int) (rnd () % (uint32_t) n) : 0;
}

/* ---- recorders: what the engine provides, logged -------------------------- */

typedef struct side_s
{
	const char	*name;
	void		(*init) (void);
	void		(*edicts) (const char *);
	/* what this side's SV_Init registered */
	xcommand_t	protocol_f, edicts_f;
	cvarcallback_t	maxedicts_cb;
	int		registry_open;	/* SV_Init is running: capture */
} side_t;

static side_t	*cur_side;
static jmp_buf	error_jmp;
static int	error_armed;
static FILE	*open_file;	/* Sys_fopen's, until the call returns */
static int	pr_getstring_calls;

static const char *cvar_name (const cvar_t *v)
{
	int i;
	if (!v)
		return "(null)";
	for (i = 0; i < NUM_CVARS; i++)
		if (all_cvars[i] == v)
			return all_cvars[i]->name;
	return "(unknown cvar)";
}

void Host_Callback_Notify (cvar_t *var)
{
	(void) var;
	fprintf (stderr, "harness bug: Host_Callback_Notify called\n");
	exit (2);
}

void SV_DebugMoveStep_Changed (cvar_t *var)
{
	(void) var;
	fprintf (stderr, "harness bug: SV_DebugMoveStep_Changed called\n");
	exit (2);
}

void Cvar_RegisterVariable (cvar_t *variable)
{
	logf_ ("Cvar_RegisterVariable(%s)", cvar_name (variable));
}

void Cvar_SetCallback (cvar_t *var, cvarcallback_t func)
{
	const char *f;
	if (func == Host_Callback_Notify)
		f = "Host_Callback_Notify";
	else if (func == SV_DebugMoveStep_Changed)
		f = "SV_DebugMoveStep_Changed";
	else if (!func)
		f = "NULL";
	else
		f = "own";
	logf_ ("Cvar_SetCallback(%s, %s)", cvar_name (var), f);
	if (cur_side->registry_open && var == &max_edicts)
		cur_side->maxedicts_cb = func;
}

void Cvar_SetValueROM (const char *var_name, const float value)
{
	logf_ ("Cvar_SetValueROM(%s, %.9g)", var_name, (double) value);
}

void SV_UserInit (void)
{
	logf_ ("SV_UserInit()");
}

void Cmd_AddCommand (const char *cmd_name, xcommand_t function)
{
	logf_ ("Cmd_AddCommand(%s, %s)", cmd_name, function ? "own" : "NULL");
	if (!cur_side->registry_open)
		return;
	if (!strcmp (cmd_name, "sv_protocol"))
		cur_side->protocol_f = function;
	else if (!strcmp (cmd_name, "sv_edicts"))
		cur_side->edicts_f = function;
}

/* the console command's words, for Cmd_Argc/Cmd_Argv */
#define MAX_ARGS	6
static int		cmd_argc;
static const char	*cmd_argv[MAX_ARGS];

int Cmd_Argc (void)
{
	logf_ ("Cmd_Argc() = %d", cmd_argc);
	return cmd_argc;
}

const char *Cmd_Argv (int arg)
{
	const char *r = (arg >= 0 && arg < cmd_argc) ? cmd_argv[arg] : "";
	logf_ ("Cmd_Argv(%d) = \"%s\"", arg, r);
	return r;
}

int COM_CheckParm (const char *parm)
{
	int r = real_COM_CheckParm (parm);
	logf_ ("COM_CheckParm(%s) = %d", parm, r);
	return r;
}

/* The protocols SV_ProtocolName knows (the real one is slice D's Rust, held to
 * its own C original by the connect harness); a recorder here so this
 * harness's archive needs only sv_main_init. */
const char *SV_ProtocolName (int protocol)
{
	const char *r;
	switch (protocol)
	{
	case PROTOCOL_RAVEN_111:	r = "Raven/H2/1.11"; break;
	case PROTOCOL_RAVEN_112:	r = "Raven/MP/1.12"; break;
	case PROTOCOL_UQE_113:		r = "UQE/1.13"; break;
	case PROTOCOL_UH2_114:		r = "Raven/MP/1.14"; break;
	case PROTOCOL_HEXENWAIL_1:	r = "Hexenwail/1"; break;
	default:			r = NULL; break;
	}
	logf_ ("SV_ProtocolName(%d) = %s", protocol, r ? r : "NULL");
	return r;
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	char	text[4096];
	va_list	ap;

	va_start (ap, fmt);
	vsnprintf (text, sizeof (text), fmt, ap);
	va_end (ap);
	logf_ ("CON_Printf(%u, \"%s\")", flags, text);
}

void Sys_Error (const char *error, ...)
{
	char	text[4096];
	va_list	ap;

	va_start (ap, error);
	vsnprintf (text, sizeof (text), error, ap);
	va_end (ap);
	logf_ ("Sys_Error(\"%s\")", text);
	if (!error_armed)
	{
		fprintf (stderr, "harness bug: Sys_Error outside a case: %s\n", text);
		exit (2);
	}
	longjmp (error_jmp, 1);
}

/* SV_Edicts' file: FS_MakePath answers one path in the run's directory, so
 * the Name is only logged; Sys_fopen opens it for real unless the case says
 * it fails. */
static char	out_path[1024];
static int	fopen_fails;

char *FS_MakePath (int base, int *error, const char *path)
{
	logf_ ("FS_MakePath(%d, %s, \"%s\")", base, error ? "error" : "NULL", path);
	return out_path;
}

FILE *Sys_fopen (const char *path, const char *mode)
{
	logf_ ("Sys_fopen(%s, \"%s\")%s", path == out_path ? "FS_MakePath's" : path, mode,
		fopen_fails ? " = NULL" : "");
	if (fopen_fails)
		return NULL;
	open_file = fopen (path, mode);
	return open_file;
}

/* pr_edict.c's: bounded by sv_max_edicts, Host_Error past it */
edict_t *EDICT_NUM (int n)
{
	logf_ ("EDICT_NUM(%d)", n);
	if (n < 0 || n >= sv_max_edicts)
		Host_Error ("%s: bad number %i", "EDICT_NUM", n);
	return (edict_t *)((byte *)sv.edicts + (n)*pr_edict_size);
}

void Host_Error (const char *error, ...)
{
	char	text[4096];
	va_list	ap;

	va_start (ap, error);
	vsnprintf (text, sizeof (text), error, ap);
	va_end (ap);
	logf_ ("Host_Error(\"%s\")", text);
	if (!error_armed)
	{
		fprintf (stderr, "harness bug: Host_Error outside a case: %s\n", text);
		exit (2);
	}
	longjmp (error_jmp, 1);
}

/* progs strings: lengths around each column width (30, 40), and bytes a
 * format would trip on */
static const char *const strtab[] = {
	"", "worldspawn", "player", "monster_imp", "%s%d%n", "a b c",
	"123456789012345678901234567890",		/* 30 */
	"12345678901234567890123456789",		/* 29 */
	"1234567890123456789012345678901",		/* 31 */
	"1234567890123456789012345678901234567890",	/* 40 */
	"123456789012345678901234567890123456789",	/* 39 */
	"12345678901234567890123456789012345678901",	/* 41 */
	"models/very/long/path/that/runs/well/past/every/column/width.mdl",
	"\t\ttabs", "caf\xc3\xa9", "SUB_Remove", "func_door", "trigger_changelevel",
	"ai_walk", "  leading", "trailing  ", "%", "progs/null.spr", "x"
};
#define NUM_STRINGS	((int)(sizeof (strtab) / sizeof (strtab[0])))

/* Out-of-table numbers are counted, not fatal: the C never asks for one,
 * so a side that does differs in the count. */
static int	pr_getstring_bad;

const char *PR_GetString (int num)
{
	pr_getstring_calls++;
	if (num < 0 || num >= NUM_STRINGS)
	{
		pr_getstring_bad++;
		return "(out of the table)";
	}
	return strtab[num];
}

/* ---- the case state ------------------------------------------------------- */

#define MAX_TEST_EDICTS		48
#define MAX_EDICT_PAD		8	/* progs fields past entvars_t, in ints */
#define NUM_FUNCTIONS		12

static unsigned char	*edict_arena;
static size_t		edict_arena_size;
static dfunction_t	functions[NUM_FUNCTIONS];
static quakeparms_t	parms;
#define MAX_ARGV	8
static char		argv_store[MAX_ARGV][32];
static char		*argv_ptrs[MAX_ARGV + 1];

/* argument words: -protocol's values, and words around them */
static const char *const words[] = {
	"-protocol", "-protocol", "-protocol", "18", "19", "20", "21", "100",
	"22", "17", "0", "-1", "999", "abc", "19abc", " 20", "+21", "0x13",
	"", "2147483647", "2147483648", "-2147483648", "-dedicated", "+map",
	"demo1", "-PROTOCOL", "--protocol", "100.5"
};
#define NUM_WORDS	((int)(sizeof (words) / sizeof (words[0])))

static const int protocols[] = {
	PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112, PROTOCOL_UQE_113,
	PROTOCOL_UH2_114, PROTOCOL_HEXENWAIL_1, 0, 17, 22, 99, 101, -1
};
#define NUM_PROTOCOLS	((int)(sizeof (protocols) / sizeof (protocols[0])))

static const float floats[] = {
	0.0f, -0.0f, 1.0f, 0.125f, 1.005f, 2.675f, -3.14159f, 99999.99f,
	1e7f, 123456789.0f, 1e30f, -1e30f, 1e-40f, 0.004999f, 0.005f, -0.005f
};
#define NUM_FLOATS	((int)(sizeof (floats) / sizeof (floats[0])))

static float rnd_float (void)
{
	switch (rnd_below (8))
	{
	case 0: return INFINITY;
	case 1: return -INFINITY;
	case 2: return NAN;
	case 3: case 4: return floats[rnd_below (NUM_FLOATS)];
	default: return (float) ((double) (int32_t) rnd () / 1000.0);
	}
}

static double rnd_double (void)
{
	switch (rnd_below (8))
	{
	case 0: return INFINITY;
	case 1: return -NAN;
	case 2: return 1e300;
	case 3: return -0.0;
	case 4: return (double) floats[rnd_below (NUM_FLOATS)];
	default: return (double) (int32_t) rnd () / 7.0;
	}
}

enum { K_INIT, K_PROTOCOL, K_MAXEDICTS, K_EDICTS_F, K_EDICTS, NUM_KINDS };
static const char *const kind_names[NUM_KINDS] = {
	"init", "protocol", "maxedicts", "edicts_f", "edicts"
};

typedef struct
{
	int	kind;
	uint64_t seed;
	/* the call's arguments, for K_EDICTS */
	char	name[64];
} case_t;

static const char *const names[] = {
	"edicts.txt", "e.txt", "", "dir/sub.txt", "%s.txt", "a b", "x"
};
#define NUM_NAMES	((int)(sizeof (names) / sizeof (names[0])))

/* Random-looking bytes, cheaply: one random byte everywhere, then 64 more at
 * random places, so a byte nothing should write is rarely zero and never
 * predictable. */
static void fill (unsigned char *p, size_t n)
{
	int i;
	if (!n)
		return;
	memset (p, (int) (rnd () | 1) & 0xff, n);
	for (i = 0; i < 64; i++)
		p[rnd () % n] = (unsigned char) rnd ();
}

/* sv outside datagram_buf, reliable_datagram_buf and signon_bufs */
static const size_t sv_spans[][2] = {
	{ 0, offsetof (server_t, datagram_buf) },
	{ offsetof (server_t, reliable_datagram), offsetof (server_t, reliable_datagram_buf) },
	{ offsetof (server_t, signon), offsetof (server_t, signon_bufs) },
	{ offsetof (server_t, ex_items), sizeof (server_t) }
};
#define NUM_SV_SPANS	((int)(sizeof (sv_spans) / sizeof (sv_spans[0])))

/* Builds the whole starting state from the case's seed.  Called once per
 * side, so both start from identical bytes. */
static void setup (const case_t *c)
{
	int	i, n, argc;

	rng_state = c->seed * 0x9E3779B97F4A7C15ull + 1;

	/* everything but the three message buffers, which are most of sv's
	 * 850 KB and which none of these functions can reach */
	for (i = 0; i < NUM_SV_SPANS; i++)
		fill ((unsigned char *) &sv + sv_spans[i][0], sv_spans[i][1] - sv_spans[i][0]);
	switch (rnd_below (5))
	{
	case 0: case 1: sv.active = false; break;
	case 2: case 3: sv.active = true; break;
	default: sv.active = (qboolean) (rnd_below (2) ? 2 : -1); break;
	}
	sv.time = rnd_double ();

	sv_protocol = rnd_below (4) ? protocols[rnd_below (5)] : protocols[rnd_below (NUM_PROTOCOLS)];
	sv_protocol_userset = (qboolean) (rnd_below (3) == 0 ? 7 : rnd_below (2));
	sv_kingofhill = (int) rnd ();
	fill ((unsigned char *) localmodels, sizeof (localmodels));

	/* the command line */
	argc = rnd_below (MAX_ARGV + 1);
	for (i = 0; i < MAX_ARGV; i++)
	{
		snprintf (argv_store[i], sizeof (argv_store[i]), "%s", words[rnd_below (NUM_WORDS)]);
		argv_ptrs[i] = argv_store[i];
	}
	if (argc > 0)
		snprintf (argv_store[0], sizeof (argv_store[0]), "hexen2");
	/* NEXTSTEP's cleared argv entries, which COM_CheckParm skips; never
	 * the word after the first -protocol, which SV_Init reads */
	if (rnd_below (6) == 0 && argc > 1)
		argv_ptrs[1 + rnd_below (argc - 1)] = NULL;
	for (i = 1; i < argc; i++)
		if (argv_ptrs[i] && !strcmp (argv_ptrs[i], "-protocol"))
		{
			if (i + 1 < MAX_ARGV && !argv_ptrs[i + 1])
				argv_ptrs[i + 1] = argv_store[i + 1];
			break;
		}
	/* argv[argc] is NULL, as main's is */
	argv_ptrs[argc] = NULL;
	argv_ptrs[MAX_ARGV] = NULL;
	memset (&parms, 0, sizeof (parms));
	parms.argc = argc;
	parms.argv = argv_ptrs;
	host_parms = &parms;

	/* the console command */
	cmd_argc = rnd_below (5) == 0 ? rnd_below (MAX_ARGS + 1) : 1 + rnd_below (3);
	cmd_argv[0] = "sv_protocol";
	for (i = 1; i < MAX_ARGS; i++)
		cmd_argv[i] = (c->kind == K_EDICTS_F) ? names[rnd_below (NUM_NAMES)]
						      : words[rnd_below (NUM_WORDS)];
	if (c->kind == K_PROTOCOL && rnd_below (2))
	{
		static char num[16];
		snprintf (num, sizeof (num), "%d", protocols[rnd_below (NUM_PROTOCOLS)]);
		cmd_argv[1] = num;
	}

	/* the edicts and progs functions */
	pr_edict_size = (int) sizeof (edict_t) + 4 * rnd_below (MAX_EDICT_PAD + 1);
	fill (edict_arena, edict_arena_size);
	n = rnd_below (6) == 0 ? -rnd_below (3) : rnd_below (MAX_TEST_EDICTS + 1);
	if (rnd_below (3) == 0 && n > 3)
		n = 1 + rnd_below (4);
	sv.num_edicts = n;
	sv.edicts = (edict_t *) edict_arena;
	/* usually room for every edict; now and then fewer, so EDICT_NUM's
	 * Host_Error cuts the table short */
	sv_max_edicts = rnd_below (8) ? MAX_TEST_EDICTS : rnd_below (MAX_TEST_EDICTS);
	for (i = 0; i < MAX_TEST_EDICTS; i++)
	{
		edict_t *e = (edict_t *) (edict_arena + (size_t) i * pr_edict_size);
		e->v.nextthink = rnd_float ();
		e->v.classname = rnd_below (NUM_STRINGS);
		e->v.model = rnd_below (NUM_STRINGS);
		e->v.think = rnd_below (NUM_FUNCTIONS);
		e->v.touch = rnd_below (NUM_FUNCTIONS);
		e->v.use = rnd_below (NUM_FUNCTIONS);
	}
	for (i = 0; i < NUM_FUNCTIONS; i++)
	{
		memset (&functions[i], 0xA5, sizeof (functions[i]));
		functions[i].s_name = rnd_below (NUM_STRINGS);
	}
	pr_functions = functions;

	fopen_fails = rnd_below (6) == 0;
	pr_getstring_calls = 0;
	pr_getstring_bad = 0;
	unlink (out_path);
}

/* After the call: the state, appended to the log. */
static void record_state (void)
{
	unsigned char	buf[65536];
	FILE		*f;
	size_t		n;
	int		i;
	uint64_t	h;

	logf_ ("-- state");
	logf_ ("sv_protocol %d, sv_protocol_userset %d, sv_kingofhill %d",
		sv_protocol, (int) sv_protocol_userset, sv_kingofhill);
	logf_ ("PR_GetString calls %d, %d outside the table", pr_getstring_calls, pr_getstring_bad);
	logf_ ("localmodels %zu bytes:", sizeof (localmodels));
	out_bytes (localmodels, sizeof (localmodels));
	out_bytes ("\n", 1);
	for (i = 0; i < NUM_SV_SPANS; i++)
		logf_ ("sv[%zu..%zu) %016llx", sv_spans[i][0], sv_spans[i][1],
			(unsigned long long) fnv ((unsigned char *) &sv + sv_spans[i][0],
						  sv_spans[i][1] - sv_spans[i][0]));
	logf_ ("edicts %016llx", (unsigned long long) fnv (edict_arena, edict_arena_size));
	logf_ ("functions %016llx", (unsigned long long) fnv (functions, sizeof (functions)));
	logf_ ("parms %016llx argv %016llx %016llx", (unsigned long long) fnv (&parms, sizeof (parms)),
		(unsigned long long) fnv (argv_ptrs, sizeof (argv_ptrs)),
		(unsigned long long) fnv (argv_store, sizeof (argv_store)));
	h = 0;
	for (i = 0; i < NUM_CVARS; i++)
		h ^= fnv (all_cvars[i], sizeof (cvar_t)) * (uint64_t) (i + 1);
	logf_ ("cvars %016llx", (unsigned long long) h);

	f = fopen (out_path, "rb");
	if (!f)
	{
		logf_ ("file: none");
		return;
	}
	n = fread (buf, 1, sizeof (buf), f);
	fclose (f);
	logf_ ("file: %zu bytes", n);
	out_bytes (buf, n);
	unlink (out_path);
}

/* ---- the sides ------------------------------------------------------------ */

static side_t	c_side = { "C", c_SV_Init, c_SV_Edicts, NULL, NULL, NULL, 0 };
static side_t	rust_side = { "Rust", SV_Init, SV_Edicts, NULL, NULL, NULL, 0 };

/* outcomes, per kind: [0] cases, [1..4] see tally() */
static long	outcomes[NUM_KINDS][5];

static void run_side (side_t *s, const case_t *c, out_t *o)
{
	o->len = 0;
	cur_out = o;
	cur_side = s;
	setup (c);

	error_armed = 1;
	if (!setjmp (error_jmp))
	{
		switch (c->kind)
		{
		case K_INIT:
			s->init ();
			break;
		case K_PROTOCOL:
			s->protocol_f ();
			break;
		case K_MAXEDICTS:
			s->maxedicts_cb (rnd_below (3) ? &max_edicts : (rnd_below (2) ? NULL : &sv_cheats));
			break;
		case K_EDICTS_F:
			s->edicts_f ();
			break;
		case K_EDICTS:
			s->edicts (c->name);
			break;
		}
	}
	else
	{
		logf_ ("(unwound from Sys_Error or Host_Error)");
		/* the engine would leave SV_Edicts' file open; close it here, so
		 * what stdio had buffered reaches the file on both sides alike */
		if (open_file)
			fclose (open_file);
	}
	open_file = NULL;
	error_armed = 0;
	record_state ();
}

/* Sorts a finished case into its kind's outcome columns. */
static void tally (const case_t *c, const out_t *o)
{
	long *t = outcomes[c->kind];
	const char *b = o->buf;
	size_t n = o->len;

	t[0]++;
	switch (c->kind)
	{
	case K_INIT:
		/* Sys_Error; a -protocol taken; -protocol present but last;
		 * started normally */
		{
			const char *m = (const char *) memmem (b, n, "COM_CheckParm(-protocol) = ", 27);
			int r = m ? atoi (m + 27) : 0;
			if (r && r < parms.argc - 1)
				t[2]++;
			else if (r)
				t[3]++;
		}
		if (memmem (b, n, "Sys_Error(", 10))
			t[1]++;
		else
			t[4]++;
		break;
	case K_PROTOCOL:
		/* shown; set; refused; usage */
		if (memmem (b, n, "\"sv_protocol\" is", 16)) t[1]++;
		if (memmem (b, n, "sv_protocol set to", 18)) t[2]++;
		if (memmem (b, n, "sv_protocol must be", 19)) t[3]++;
		if (memmem (b, n, "usage: sv_protocol", 18)) t[4]++;
		break;
	case K_MAXEDICTS:
		/* announced; silent */
		if (memmem (b, n, "max_edicts will not", 19)) t[1]++; else t[2]++;
		break;
	case K_EDICTS_F:
	case K_EDICTS:
		/* no map; could not open; written with edicts; written empty.
		 * EDICT_NUM's Host_Error counts as "with edicts" for the verb,
		 * and is column 1 of the direct calls, which have no map check. */
		if (memmem (b, n, "Host_Error(", 11)) t[c->kind == K_EDICTS ? 1 : 3]++;
		else if (memmem (b, n, "can only be executed", 20)) t[1]++;
		else if (memmem (b, n, "Could not open", 14)) t[2]++;
		else if (memmem (b, n, "file: none", 10)) ;
		else if (sv.num_edicts > 1) t[3]++;
		else t[4]++;
		break;
	}
}

static void report_mismatch (long i, const case_t *c, const out_t *a, const out_t *b)
{
	size_t	k = 0, start, end;

	while (k < a->len && k < b->len && a->buf[k] == b->buf[k])
		k++;
	start = k;
	while (start > 0 && a->buf[start - 1] != '\n')
		start--;
	fprintf (stderr, "MISMATCH: case %ld (%s, seed %llu): C %zu bytes, Rust %zu bytes, first difference at byte %zu\n",
		i, kind_names[c->kind], (unsigned long long) c->seed, a->len, b->len, k);
	end = k + 400;
	fprintf (stderr, "  C   : %.*s\n", (int) ((end < a->len ? end : a->len) - start), a->buf + start);
	fprintf (stderr, "  Rust: %.*s\n", (int) ((end < b->len ? end : b->len) - start), b->buf + start);
}

/* Each side's SV_Init once, so its registered commands and callback are
 * known: the cases call those, as the engine's console and Cvar_Set do. */
static void capture_registrations (side_t *s, out_t *o)
{
	case_t c;

	memset (&c, 0, sizeof (c));
	c.kind = K_INIT;
	o->len = 0;
	cur_out = o;
	cur_side = s;
	setup (&c);
	parms.argc = 1;
	sv_protocol = PROTOCOL_RAVEN_112;
	s->registry_open = 1;
	error_armed = 1;
	if (setjmp (error_jmp))
	{
		fprintf (stderr, "harness bug: %s SV_Init failed during capture\n", s->name);
		exit (2);
	}
	s->init ();
	error_armed = 0;
	s->registry_open = 0;
	if (!s->protocol_f || !s->edicts_f || !s->maxedicts_cb)
	{
		fprintf (stderr, "FAIL: %s SV_Init did not register sv_protocol, sv_edicts and the max_edicts callback\n", s->name);
		exit (1);
	}
}

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 100000;
	long	i, mismatches = 0;
	int	kk;
	out_t	a = { 0 }, b = { 0 };
	char	dir[] = "/tmp/sv-main-init-XXXXXX";
	const char *tmp = getenv ("TMPDIR");
	char	dirbuf[900];
	long	dump = getenv ("HARNESS_DUMP") ? atol (getenv ("HARNESS_DUMP")) : -1;

	if (tmp && *tmp)
	{
		snprintf (dirbuf, sizeof (dirbuf), "%s/sv-main-init-XXXXXX", tmp);
		if (!mkdtemp (dirbuf))
		{
			perror ("mkdtemp");
			return 2;
		}
		snprintf (out_path, sizeof (out_path), "%s/edicts.out", dirbuf);
	}
	else
	{
		if (!mkdtemp (dir))
		{
			perror ("mkdtemp");
			return 2;
		}
		snprintf (out_path, sizeof (out_path), "%s/edicts.out", dir);
	}

	edict_arena_size = (size_t) MAX_TEST_EDICTS * (sizeof (edict_t) + 4 * MAX_EDICT_PAD);
	edict_arena = (unsigned char *) malloc (edict_arena_size);
	if (!edict_arena)
		return 2;

	/* the layouts the Rust reads must be this build's */
	if (SvMainInit_TargetFacts.v_nextthink != offsetof (entvars_t, nextthink) ||
	    SvMainInit_TargetFacts.function_s_name != offsetof (dfunction_t, s_name) ||
	    SvMainInit_TargetFacts.localmodel_size != sizeof (localmodels[0]) ||
	    SvMainInit_TargetFacts.max_models != MAX_MODELS ||
	    SvMainInit_TargetFacts.sv_ce_max_size != &sv_ce_max_size)
	{
		fprintf (stderr, "harness bug: sv_main_target.c's facts disagree with this build\n");
		return 2;
	}

	capture_registrations (&c_side, &a);
	capture_registrations (&rust_side, &b);
	if (c_side.protocol_f != c_SV_Protocol_f || c_side.edicts_f != c_Sv_Edicts_f ||
	    c_side.maxedicts_cb != c_Max_Edicts_f)
	{
		fprintf (stderr, "harness bug: the C side registered something other than its own functions\n");
		return 2;
	}
	if (a.len != b.len || memcmp (a.buf, b.buf, a.len))
	{
		case_t c0;
		memset (&c0, 0, sizeof (c0));
		report_mismatch (-1, &c0, &a, &b);
		return 1;
	}
	printf ("registrations: both sides register sv_protocol, sv_edicts and the max_edicts callback\n");

	for (i = 0; i < ncases; i++)
	{
		case_t c;

		memset (&c, 0, sizeof (c));
		c.seed = (uint64_t) i + 1;
		/* init 20%, protocol 30%, maxedicts 5%, edicts_f 20%, edicts 25% */
		kk = (int) (i % 20);
		c.kind = kk < 4 ? K_INIT : kk < 10 ? K_PROTOCOL : kk < 11 ? K_MAXEDICTS
			: kk < 15 ? K_EDICTS_F : K_EDICTS;
		if (c.kind == K_EDICTS)
			snprintf (c.name, sizeof (c.name), "%s", names[(i / 20) % NUM_NAMES]);

		run_side (&c_side, &c, &a);
		run_side (&rust_side, &c, &b);
		/* HARNESS_DUMP=N: case N's C-side result, to read by eye */
		if (dump == i)
			fwrite (a.buf, 1, a.len, stdout);
		if (a.len != b.len || memcmp (a.buf, b.buf, a.len))
		{
			report_mismatch (i, &c, &a, &b);
			/* HARNESS_FAIL_FAST (the mutation runs): stop at the first */
			if (++mismatches >= 5 || getenv ("HARNESS_FAIL_FAST"))
				break;
			continue;
		}
		/* the tally reads sv after the Rust side, which matched the C */
		tally (&c, &a);
	}

	for (kk = 0; kk < NUM_KINDS; kk++)
		printf ("outcomes: %s %ld %ld %ld %ld %ld\n", kind_names[kk],
			outcomes[kk][0], outcomes[kk][1], outcomes[kk][2],
			outcomes[kk][3], outcomes[kk][4]);

	unlink (out_path);
	*strrchr (out_path, '/') = 0;
	rmdir (out_path);

	if (mismatches)
	{
		printf ("sv_main_init differential harness (h2): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_init differential harness (h2): PASS (%ld cases, byte for byte: call log, console, Sys_Error, protocol state, localmodels, the edicts file)\n", ncases);
	return 0;
}
