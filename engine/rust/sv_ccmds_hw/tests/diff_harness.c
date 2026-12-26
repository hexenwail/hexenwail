/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * engine/rust/src/sv_ccmds_hw.rs against the frozen C original of
 * HexenWorld's sv_ccmds.c (original.c, every function renamed c_*), in one
 * binary.  Each case registers the commands through the side's
 * SV_InitOperatorCommands, then runs one to three operator command lines
 * through the functions that side registered, as Cmd_ExecuteString would.
 *
 * Every engine function they call is a recorder here.  It appends its name,
 * its arguments and the live host_client, sv_player and self to a call
 * log, then does what the engine's does to the state read afterwards: the
 * tokenizer tokenizes, the info functions edit the info string,
 * Cvar_SetQuick is cvar.c's (flags, integer, callback), Sys_fopen
 * opens an in-memory file (fclose and fflush are logged on their way to the
 * C library), SV_DropClient makes the client a zombie, PR_ExecuteProgram
 * and SV_DropClient may move sv_player and self, Sys_Quit leaves.
 *
 * Each case runs once per side in a forked child from the same seed.  The
 * child copies the call log, every client (all but the packet entity
 * frames, which no operator command reads), every edict, the progs
 * globals, the master list and the guard after it, the log files by open
 * order, the info strings, the cvars serverinfo can rewrite, host_client,
 * sv_player and the flood protection settings to shared memory, and the
 * parent compares the two byte for byte.  Sys_Quit snapshots and exits, and
 * a crash is compared by its signal, so the fatal paths compare too.
 *
 * The C goes in twice.  c_ is plain IEEE C, which the Rust must match.  f_
 * is the engine's -O2 -ffast-math build, only counted against the Rust: it
 * must agree on every case whose fixture drew no NaN (see sv_ccmds_hw.rs).
 *
 * #1179 is fixed in the port and the oracle together, so it is checked per
 * side as well, not only C against Rust: no side may touch the guard after
 * master_adr, and setmaster with ten addresses must keep eight and warn
 * (masters_past below).  So are the #1180 fixes (fixed_1180 below): kick
 * runs no QuakeC, serverinfo respects a cvar's flags and sets its integer,
 * say strips only a closing quote, floodprot with protection off prints no
 * usage, and status's siege time left is a clock.  And #1149 (fixed_1149):
 * restart is registered and does nothing, whatever its arguments.
 */
#define _GNU_SOURCE
#include "quakedef.h"
#include <dlfcn.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ORACLE(p) void p##SV_InitOperatorCommands (void);
ORACLE (c_)
ORACLE (f_)
enum side { C_SIDE, RUST_SIDE, FAST_SIDE };
#define CALL(f, ...) (side == RUST_SIDE ? f : side == C_SIDE ? c_##f : f_##f) (__VA_ARGS__)
size_t SvCcmdsHw_TargetFactsSize (void);
size_t SvCcmdsHw_RustFactsSize (void);

/* Children leave through _exit, which skips libgcov's exit hook, so the
 * coverage build flushes its counters first. */
#ifdef HARNESS_GCOV
extern void __gcov_dump (void);
#endif
__attribute__((noreturn)) static void leave (int code)
{
#ifdef HARNESS_GCOV
	__gcov_dump ();
#endif
	_exit (code);
}

/* ---- the engine's storage ---- */
server_t	sv;
server_static_t	svs;
client_t	*host_client;
edict_t		*sv_player;
sv_globals_t	sv_globals;
FILE		*sv_logfile, *sv_fraglogfile;
netadr_t	net_local_adr;
redirect_t	sv_redirected;
char		localinfo[MAX_LOCALINFO_STRING + 1];
qboolean	sv_allow_cheats;
int		fp_messages, fp_persecond, fp_secondsdead;
char		fp_msg[255];
cvar_t		dmMode = {"dmMode", "0", CVAR_NONE};
/* master_adr, with a guard after it that setup fills with GUARD_BYTE:
 * setmaster past MAX_MASTERS wrote there before #1179 */
#define STR_(x)	#x
#define STR(x)	STR_(x)
enum { GUARD_ADRS = 8, GUARD_BYTE = 0xa5 };
struct masters { netadr_t adr[MAX_MASTERS]; netadr_t guard[GUARD_ADRS]; };
struct masters master_store __asm__ (STR(__USER_LABEL_PREFIX__) "master_adr");

/* ---- fixture storage ---- */
enum { NEDICTS = MAX_CLIENTS + 2, NPROGS = 16, LOGMAX = 1 << 20, LINEMAX = 1600, NCVARS = 4,
       NFILES = 3100, ZPOOL = 16 };	/* NFILES: three fraglogfiles past 1000 frag logs */
#define ESIZE	((int)((sizeof (edict_t) + 15) & ~15))
static _Alignas(16) byte arena[NEDICTS * ESIZE];
#define EDICT(n)	((edict_t *)(arena + (size_t)(n) * ESIZE))
static union { float f; int i; } globals[NPROGS];
enum { G_TIME, G_SELF, G_CLIENTKILL, G_SMITE, G_DEFLOSSES, G_ATTLOSSES };

/* the cvars Cvar_FindVar knows; serverinfo sets them.  setup gives each its
 * flags: registered or not, now and then read-only or locked, and the three
 * the engine mirrors in svs.info the serverinfo callback. */
enum { C_TIMELIMIT, C_FRAGLIMIT, C_HOSTNAME, C_SAMELEVEL };
static cvar_t cvars[NCVARS] = {
	{"timelimit", "", CVAR_NONE}, {"fraglimit", "", CVAR_NONE}, {"hostname", "", CVAR_NONE},
	{"samelevel", "", CVAR_NONE}
};
static char zpool[ZPOOL][LINEMAX];
static int zcount;

static char long_name[1400];

/* ---- fixture ---- */
struct fixture {
	unsigned seed;
	int float_mode;			/* 0 any, 1 finite only, 2 no NaN */
	int cheats, frag_existing, write_fails, makepath_long, qc_moves, drop_moves;
	float timelimit, fraglimit;
	int ncmds;
	char line[3][LINEMAX];
};
static struct fixture fx;

/* ---- observation ---- */
#define CL_HEAD		offsetof (client_t, frames)
#define CL_TAIL		offsetof (client_t, download)
struct observation {
	int fatal, truncated;
	size_t loglen;
	char log[LOGMAX];
	unsigned long long sv_hash, localinfo_hash;
	char info[MAX_SERVERINFO_STRING];
	double last_heartbeat;
	ptrdiff_t host, player;
	int logfile, fraglogfile, cheats;
	struct masters masters;
	byte head[MAX_CLIENTS][CL_HEAD];
	byte tail[MAX_CLIENTS][sizeof (client_t) - CL_TAIL];
	byte ents[NEDICTS * ESIZE];
	int globals[NPROGS];
	char cvar_string[NCVARS][LINEMAX];
	float cvar_value[NCVARS];
	int cvar_integer[NCVARS];
	unsigned cvar_flags[NCVARS];
	int fp[3];
	char fp_msg[255];
	int violation;			/* #1179 invariants, checked per side */
};
static struct observation *obs, *shared;
static const char *phase;
static unsigned long long comparisons, children, fatals, signals;
static int logging = 1;

/* outcomes the generator must reach, found in the C side's log */
static const char *const outcome[] = {
	"Setting nomaster mode", "Master server at", "NET_SendPacket", "Shutting down", "Sys_Quit",
	"File logging off", "Logging text to", "Failed opening hwsv.log", "Frag file logging off",
	"Can't open any logfiles", "Logging frags to", "fclose", "fflush", "is not on the server",
	"You must run the server with -cheats", "godmode ON", "godmode OFF", "noclip ON",
	"noclip OFF", "map <levelname>", "Current level", "Can't find", "SV_SpawnServer",
	"SV_SpawnServer demo1 (null)", "reconnect", "was kicked", "Couldn't find user number",
	"is already dead", "Smitten by GOD", "SmitePlayer", "timeleft", "deflosses",
	"time             :", "CONNECTING", "ZOMBIE", " (s)", "userid frags", "GOD SAYS",
	"ServerAdmin", "Server info settings", "usage: serverinfo", "Star variables",
	"Z_Free", "fullserverinfo", "Cvar_SetQuick", "-> read-only", "-> unchanged",
	"-> unregistered", "-> set", "SV_Callback_Serverinfo", "Local info settings", "usage: localinfo",
	"Info_SetValueForKey localinfo", "Usage: info", "Info_Print userinfo", "Current *gamedir",
	"Usage: sv_gamedir", "single directory name", "Info_SetValueForStarKey svs.info *gamedir",
	"Current floodprot settings", "No floodprots enabled", "Usage: floodprot",
	"All values must be positive", "Can only track up to 10", "Current msg",
	"Usage: floodprotmsg", "Current gamedir", "Usage: gamedir", "FS_Gamedir",
	"*cheats", "SV_CalcPing", "SV_DropClient", "unknown command",
	"master servers; ignoring"
};
#define NOUTCOMES	((int)(sizeof outcome / sizeof outcome[0]))
static unsigned long long outcome_count[NOUTCOMES];
enum { P_NAN, P_FLOOR_RANGE, P_RECIP, P_SIEGE_PAST, P_DROP_ZERO, P_OVERLONG, P_CHEAT_EDGE,
       P_MASTERS_PAST, P_COUNT };
static const char *const path_name[P_COUNT] = {
	"NaN fixture", "status floors a value past the int range",
	"status packets or response time by the reciprocal differs", "siege clock past the limit (0:00)", "drop rate over no packets", "say past 1023 bytes",
	"cheat or smite target at a float edge",
	"setmaster past MAX_MASTERS (#1179)"
};
static unsigned paths;
static unsigned long long path_count[P_COUNT];

#define CHECK(c) do { if (!(c)) { \
	fprintf (stderr, "%s:%d: %s (seed %u): %s\n", __FILE__, __LINE__, phase, fx.seed, #c); \
	exit (1); } } while (0)

static void logf_ (const char *fmt, ...) FUNC_PRINTF(1,2);
static void logf_ (const char *fmt, ...)
{
	va_list args;
	int n;
	if (!obs || !logging)
		return;
	va_start (args, fmt);
	n = vsnprintf (obs->log + obs->loglen, LOGMAX - obs->loglen, fmt, args);
	va_end (args);
	if (n < 0 || (size_t) n >= LOGMAX - obs->loglen)
		obs->truncated = 1;
	else
		obs->loglen += n;
}

static unsigned long long fnv (const void *p, size_t n, unsigned long long h)
{
	const byte *b = p;
	unsigned long long w;
	for (; n >= 8; n -= 8, b += 8) {
		memcpy (&w, b, 8);
		h = (h ^ w) * 0xff51afd7ed558ccdULL;
		h ^= h >> 29;
	}
	while (n--)
		h = (h ^ *b++) * 0x100000001b3ULL;
	return h;
}

static int client_index (const client_t *c)
{
	ptrdiff_t d = (const byte *) c - (const byte *) svs.clients;
	if (!c)
		return -1;
	CHECK (d >= 0 && d % sizeof (client_t) == 0 && d < (ptrdiff_t) sizeof svs.clients);
	return (int) (d / sizeof (client_t));
}

static int edict_index (const edict_t *e)
{
	ptrdiff_t d = (const byte *) e - arena;
	if (!e)
		return -1;
	CHECK (d >= 0 && d % ESIZE == 0 && d < (ptrdiff_t) sizeof arena);
	return (int) (d / ESIZE);
}

/* who host_client, sv_player and self are, and the player's edict */
static void state (const char *what)
{
	if (!obs || !logging)
		return;
	logf_ ("%s | host %d player %d self %d player %016llx\n", what, client_index (host_client),
	       edict_index (sv_player), globals[G_SELF].i, sv_player ? fnv (sv_player, ESIZE, 1) : 0);
}

static const char *info_name (const char *s)
{
	static char name[32];
	if (s == svs.info)
		return "svs.info";
	if (s == localinfo)
		return "localinfo";
	snprintf (name, sizeof name, "userinfo %d",
		  client_index ((const client_t *) (s - offsetof (client_t, userinfo))));
	return name;
}

/* ---- the files: Sys_fopen's, by the order they were opened ---- */
static FILE *file_ptr[NFILES];
static int file_count;
static char file_buf[16][256];

static int file_label (FILE *f)
{
	int i;
	if (!f)
		return -1;
	for (i = 0; i < file_count; i++)
		if (file_ptr[i] == f)
			return i;
	return -2;
}

FILE *Sys_fopen (const char *path, const char *mode)
{
	FILE *f = NULL;
	int n = -1;
	if (!strcmp (mode, "r")) {
		/* frag_<n>.log exists for n below the fixture's count */
		const char *p = strstr (path, "frag_");
		if (p && sscanf (p, "frag_%d.log", &n) == 1 && n < fx.frag_existing)
			f = fmemopen (file_buf[file_count % 16], sizeof file_buf[0], "r");
	} else if (!fx.write_fails) {
		f = fmemopen (file_buf[file_count % 16], sizeof file_buf[0], "w");
	}
	if (f) {
		CHECK (file_count < NFILES);
		file_ptr[file_count++] = f;
	}
	logf_ ("Sys_fopen %zu \"%s\" %s -> %d\n", strlen (path),
	       strlen (path) > 40 ? path + strlen (path) - 40 : path, mode, file_label (f));
	return f;
}

/* The C library's, logged when the file is one of ours.  gcov's own files
 * come through here too, and go straight on. */
int fclose (FILE *f)
{
	static int (*real) (FILE *);
	int label = file_label (f);
	if (!real)
		real = (int (*) (FILE *)) dlsym (RTLD_NEXT, "fclose");
	if (label >= 0) {
		logf_ ("fclose %d\n", label);
		file_ptr[label] = NULL;
	}
	return real (f);
}

int fflush (FILE *f)
{
	static int (*real) (FILE *);
	int label = f ? file_label (f) : -1;
	if (!real)
		real = (int (*) (FILE *)) dlsym (RTLD_NEXT, "fflush");
	if (label >= 0)
		logf_ ("fflush %d\n", label);
	return real (f);
}

/* ---- recorders ---- */
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("CON %u %s|\n", flags, text);
}

void SV_ClientPrintf (client_t *cl, int level, const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("SV_ClientPrintf %d %d %s", client_index (cl), level, text);
	state ("  after SV_ClientPrintf");
}

void SV_BroadcastPrintf (int level, const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("SV_BroadcastPrintf %d %s", level, text);
	state ("  after SV_BroadcastPrintf");
}

void SV_BroadcastCommand (const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("SV_BroadcastCommand %s", text);
}

/* ---- the tokenizer, as the engine's: argv, and the args after argv[0] ---- */
#define MAXARGS	80
static char token_buf[LINEMAX + MAXARGS];
static char args_buf[LINEMAX];
static const char *argv_[MAXARGS];
static int argc_;
static const char *args_ = "";

static void tokenize (const char *text)
{
	char *out = token_buf;
	argc_ = 0;
	args_ = "";
	for (;;) {
		while (*text && *text <= ' ' && *text != '\n')
			text++;
		if (*text == '\n' || !*text)
			break;
		if (argc_ == 1) {
			q_strlcpy (args_buf, text, sizeof args_buf);
			args_ = args_buf;
		}
		if (argc_ == MAXARGS)
			break;
		argv_[argc_++] = out;
		if (*text == '"') {
			text++;
			while (*text && *text != '"')
				*out++ = *text++;
			if (*text == '"')
				text++;
		} else {
			while (*text > ' ')
				*out++ = *text++;
		}
		*out++ = 0;
	}
}
int Cmd_Argc (void)			{ return argc_; }
const char *Cmd_Argv (int arg)		{ return arg >= 0 && arg < argc_ ? argv_[arg] : ""; }
const char *Cmd_Args (void)		{ return args_; }

/* the commands the side registered */
static struct { const char *name; xcommand_t fn; } commands_added[32];
static int ncommands_added;

void Cmd_AddCommand (const char *cmd_name, xcommand_t function)
{
	logf_ ("Cmd_AddCommand %s\n", cmd_name);
	CHECK (ncommands_added < 32 && function);
	commands_added[ncommands_added].name = cmd_name;
	commands_added[ncommands_added++].fn = function;
}

int COM_CheckParm (const char *parm)
{
	logf_ ("COM_CheckParm %s -> %d\n", parm, fx.cheats);
	return fx.cheats;
}

/* ---- cvars and the zone ---- */
float Cvar_VariableValue (const char *var_name)
{
	float v = !strcmp (var_name, "timelimit") ? fx.timelimit :
		  !strcmp (var_name, "fraglimit") ? fx.fraglimit : 0;
	logf_ ("Cvar_VariableValue %s -> %a\n", var_name, v);
	return v;
}

cvar_t *Cvar_FindVar (const char *var_name)
{
	int i;
	for (i = 0; i < NCVARS; i++) {
		if (!strcmp (cvars[i].name, var_name)) {
			logf_ ("Cvar_FindVar %s -> %d\n", var_name, i);
			return &cvars[i];
		}
	}
	logf_ ("Cvar_FindVar %s -> none\n", var_name);
	return NULL;
}

void Z_Free (void *ptr)
{
	logf_ ("Z_Free \"%s\"\n", (const char *) ptr);
	/* poisoned: a second read of a freed string shows */
	memset (ptr, '#', strlen (ptr));
}

char *Z_Strdup (const char *s)
{
	char *p;
	logf_ ("Z_Strdup \"%s\"\n", s);
	CHECK (zcount < ZPOOL && strlen (s) < LINEMAX);
	p = zpool[zcount++];
	strcpy (p, s);
	return p;
}

static int cvar_index (const cvar_t *var)
{
	ptrdiff_t i = var - cvars;
	CHECK (i >= 0 && i < NCVARS);
	return (int) i;
}

/* sv_main_hw.rs's SV_Callback_Serverinfo, as the engine registers it on the
 * cvars it mirrors in svs.info */
static void serverinfo_callback (cvar_t *var)
{
	logf_ ("SV_Callback_Serverinfo %d\n", cvar_index (var));
	Info_SetValueForKey (svs.info, var->name, var->string, MAX_SERVERINFO_STRING);
	SV_BroadcastCommand ("fullserverinfo \"%s\"\n", svs.info);
}

/* cvar.c's Cvar_SetQuick, step for step */
void Cvar_SetQuick (cvar_t *var, const char *value)
{
	size_t len = strlen (value);
	int i = cvar_index (var);
	logf_ ("Cvar_SetQuick %d \"%s\" flags %#x ", i, value, var->flags);
	if (var->flags & (CVAR_ROM|CVAR_LOCKED)) {
		logf_ ("-> read-only\n");
		return;
	}
	if (!(var->flags & CVAR_REGISTERED)) {
		logf_ ("-> unregistered\n");
		return;
	}
	if (!strcmp (var->string, value)) {
		logf_ ("-> unchanged\n");
		return;
	}
	logf_ ("-> set\n");
	var->flags |= CVAR_CHANGED;
	if (len != strlen (var->string)) {
		Z_Free ((void *) var->string);
		CHECK (zcount < ZPOOL && len < LINEMAX);
		var->string = zpool[zcount++];
	}
	memcpy ((char *) var->string, value, len + 1);
	var->value = atof (var->string);
	var->integer = (int) var->value;
	if (var->callback)
		var->callback (var);
}

/* ---- info strings: \key\value pairs ---- */
const char *Info_ValueForKey (const char *s, const char *key)
{
	static char value[4][512];
	static int which;
	char k[512];
	char *v = value[which = (which + 1) & 3];
	logf_ ("Info_ValueForKey %s %s\n", info_name (s), key);
	*v = 0;
	if (*s == '\\')
		s++;
	while (*s) {
		int n = 0;
		while (*s && *s != '\\' && n < 511)
			k[n++] = *s++;
		k[n] = 0;
		if (*s == '\\')
			s++;
		n = 0;
		while (*s && *s != '\\' && n < 511)
			v[n++] = *s++;
		v[n] = 0;
		if (!strcmp (k, key))
			return v;
		if (*s == '\\')
			s++;
	}
	*v = 0;
	return v;
}

static void info_set (const char *fn, char *s, const char *key, const char *value, size_t maxsize)
{
	char add[2048];
	logf_ ("%s %s %s \"%s\" %zu\n", fn, info_name (s), key, value, maxsize);
	q_snprintf (add, sizeof add, "\\%s\\%s", key, value);
	if (strlen (s) + strlen (add) < maxsize)
		q_strlcat (s, add, maxsize);
}

void Info_SetValueForKey (char *s, const char *key, const char *value, size_t maxsize)
{
	info_set ("Info_SetValueForKey", s, key, value, maxsize);
}

void Info_SetValueForStarKey (char *s, const char *key, const char *value, size_t maxsize)
{
	info_set ("Info_SetValueForStarKey", s, key, value, maxsize);
}

void Info_Print (const char *s)
{
	logf_ ("Info_Print %s \"%s\"\n", info_name (s), s);
}

/* ---- the network ---- */
short ShortSwap (short l)
{
	return (short) (((unsigned short) l >> 8) | ((unsigned short) l << 8));
}

qboolean NET_StringToAdr (const char *s, netadr_t *a)
{
	unsigned h = (unsigned) fnv (s, strlen (s), 5);
	const char *colon = strchr (s, ':');
	int ok = *s && strncmp (s, "bad", 3);
	/* a failed parse still writes, as the engine's may */
	a->ip[0] = (byte) h; a->ip[1] = (byte) (h >> 8); a->ip[2] = (byte) (h >> 16); a->ip[3] = 9;
	a->port = colon ? (unsigned short) atoi (colon + 1) : 0;
	logf_ ("NET_StringToAdr \"%s\" %d -> %d\n", s,
	       (int) (a - master_store.adr), ok);
	return ok;
}

static const char *adr_string (const netadr_t *a, int base)
{
	static char text[2][64];
	static int which;
	char *t = text[which ^= 1];
	if (a->ip[0] == 250)
		snprintf (t, 64, "[fe80::%d:%d:%d]-long-address", a->ip[1], a->ip[2], a->ip[3]);
	else if (base)
		snprintf (t, 64, "%d.%d.%d.%d", a->ip[0], a->ip[1], a->ip[2], a->ip[3]);
	else
		snprintf (t, 64, "%d.%d.%d.%d:%d", a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	return t;
}

const char *NET_AdrToString (const netadr_t *a)
{
	logf_ ("NET_AdrToString %s\n", a == &net_local_adr ? "local" : "master");
	return adr_string (a, 0);
}

const char *NET_BaseAdrToString (const netadr_t *a)
{
	logf_ ("NET_BaseAdrToString %d\n",
	       client_index ((const client_t *) ((const byte *) a - offsetof (client_t, netchan.remote_address))));
	return adr_string (a, 1);
}

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	const byte *b = data;
	logf_ ("NET_SendPacket %d %02x %02x -> %d (%s)\n", length, b[0], b[1],
	       (int) (to - master_store.adr), adr_string (to, 0));
}

/* ---- the rest of the server ---- */
void SV_FinalMessage (const char *message)	{ logf_ ("SV_FinalMessage %s", message); }
void SV_Shutdown (void)				{ logf_ ("SV_Shutdown\n"); }
void SV_SendMessagesToAll (void)		{ logf_ ("SV_SendMessagesToAll\n"); }
const char *FS_GetGamedir (void)		{ logf_ ("FS_GetGamedir\n"); return "hw"; }
void FS_Gamedir (const char *dir)		{ logf_ ("FS_Gamedir \"%s\"\n", dir); }

static void snapshot (void);
void Sys_Quit (void)
{
	logf_ ("Sys_Quit\n");
	if (obs)
		obs->fatal = 5;
	snapshot ();
	leave (5);
}

char *FS_MakePath (int base, int *error, const char *path)
{
	static char buf[MAX_OSPATH];
	logf_ ("FS_MakePath %d %p %s\n", base, (void *) error, path);
	snprintf (buf, sizeof buf, "%s/%s", fx.makepath_long ? long_name : "/home/u/.hexen2/hw", path);
	return buf;
}

char *FS_MakePath_VABUF (int base, int *error, char *buf, size_t siz, const char *format, ...)
{
	char tail[256];
	va_list args;
	va_start (args, format);
	vsnprintf (tail, sizeof tail, format, args);
	va_end (args);
	q_snprintf (buf, siz, "%s/%s", fx.makepath_long ? long_name : "/home/u/.hexen2/hw", tail);
	/* the length and the tail: a thousand long paths would fill the log */
	logf_ ("FS_MakePath_VABUF %d %p %zu %zu %s\n", base, (void *) error, siz, strlen (buf),
	       strlen (buf) > 20 ? buf + strlen (buf) - 20 : buf);
	return buf;
}

qboolean FS_FileExists (const char *filename, unsigned int *path_id)
{
	int yes = !strcmp (filename, "maps/demo1.bsp") || !strcmp (filename, "maps/village1.bsp") ||
		  !strncmp (filename, "maps/LLLL", 9);
	logf_ ("FS_FileExists \"%s\" %p -> %d\n", filename, (void *) path_id, yes);
	return yes;
}

const char *SV_GetLevelname (void)
{
	logf_ ("SV_GetLevelname\n");
	return fx.seed % 7 ? "The Ruined Village" : "";
}

void SV_SpawnServer (const char *server, const char *startspot)
{
	logf_ ("SV_SpawnServer %s %s\n", server, startspot ? startspot : "(null)");
	sv.state = ss_active;
	q_strlcpy (sv.name, server, sizeof sv.name);
}

static unsigned rng_state;
static unsigned rnd (void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}
static int chance (int percent)	{ return (int) (rnd () % 100) < percent; }

void SV_DropClient (client_t *drop)
{
	logf_ ("SV_DropClient %d\n", client_index (drop));
	state ("  in SV_DropClient");
	drop->state = cs_zombie;
	/* ClientDisconnect runs QuakeC: the C re-reads sv_player */
	if (fx.drop_moves)
		sv_player = EDICT (1 + rnd () % (NEDICTS - 1));
}

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	logf_ ("PR_ExecuteProgram %d %s self %d time %a\n", fnum, funcname, globals[G_SELF].i,
	       globals[G_TIME].f);
	state ("  in PR_ExecuteProgram");
	if (fx.qc_moves) {
		globals[G_SELF].i = (int) rnd ();
		sv_player = EDICT (rnd () % NEDICTS);
		host_client = &svs.clients[rnd () % MAX_CLIENTS];
	}
}

int SV_CalcPing (client_t *cl)
{
	int i = client_index (cl);
	logf_ ("SV_CalcPing %d\n", i);
	return i == 3 ? 999999 : i == 4 ? -5 : i * 37 + (int) (fx.seed % 50);
}

/* ---- the case ---- */
static float odd_float (void)
{
	/* past the int range on purpose: x86 converts those to INT_MIN */
	static const float edge[] = {
		0, -0.0f, 1, -1, 0.5f, 2.5f, 255.9f, 1e10f, -1e10f, 2147483648.0f, -2147483904.0f,
		3e9f, -3e9f, 2147483520.0f, -2147483648.0f, 3.4e38f, 0.999f, 8, 3, 64, 65, 589824,
		-256, -1000
	};
	switch (rnd () % 8) {
	case 0: case 1: return edge[rnd () % (sizeof edge / sizeof edge[0])];
	case 2:
		if (fx.float_mode == 1)
			return edge[rnd () % (sizeof edge / sizeof edge[0])];
		if (fx.float_mode == 0 && chance (50)) {
			paths |= 1u << P_NAN;
			return NAN;
		}
		return chance (50) ? INFINITY : -INFINITY;
	case 3: return (float) ((int) (rnd () % 600) - 300) / 7.0f;
	default: return (float) ((int) (rnd () % 512) - 128);
	}
}

static double odd_double (double base)
{
	switch (rnd () % 10) {
	case 0: return (double) odd_float ();
	case 1: return base + (double) (rnd () % 4000) - 2000.0;
	case 2: return 0;
	case 3: return base - 1e10;
	case 4: return base + 3e9;
	default: return base + (double) ((int) (rnd () % 40) - 20) / 4.0;
	}
}

static int odd_int (void)
{
	/* 6553606, 6553613 and -2147481694 packets print differently by the
	 * reciprocal (see recip_differs) */
	static const int edge[] = { 0, 1, -1, 2, 99, 100, 2147483647, -2147483647 - 1, 1000, 12345,
				    6553606, 6553613, -2147481694 };
	return chance (40) ? edge[rnd () % (sizeof edge / sizeof edge[0])] : (int) (rnd () % 2000);
}

static const char *pick_name (void)
{
	static char name[64];
	static const char *const names[] = {
		"player", "Paladin of the Pentacle", "", "a\"quote", "%s%n%d", "x", "sixteen-chars-xx"
	};
	if (chance (10)) {
		memset (name, 'n', 31);
		name[31] = 0;
		return name;
	}
	return names[rnd () % (sizeof names / sizeof names[0])];
}

static void put (char **p, const char *end, const char *fmt, ...) FUNC_PRINTF(3,4);
static void put (char **p, const char *end, const char *fmt, ...)
{
	va_list args;
	int n;
	va_start (args, fmt);
	n = vsnprintf (*p, end - *p, fmt, args);
	va_end (args);
	if (n > 0)
		*p += n < end - *p ? n : end - *p - 1;
}

/* a userid: one on the server most of the time */
static int pick_uid (void)
{
	if (chance (75))
		return svs.clients[rnd () % MAX_CLIENTS].userid;
	return odd_int ();
}

static const char *const commands[] = {
	"setmaster", "quit", "logfile", "fraglogfile", "god", "noclip", "give", "map", "kick",
	"smite", "status", "say", "heartbeat", "serverinfo", "localinfo", "user", "gamedir",
	"sv_gamedir", "floodprot", "floodprotmsg", "unregistered"
};
#define NCOMMANDS	((int)(sizeof commands / sizeof commands[0]))

/* an operator command line, its arguments drawn for the command */
static void make_command (char *out)
{
	static const char *const values[] = {
		"20", "0", "-1", "\"two words\"", "1e40", "nan", "x", "", "3.5", "2147483648"
	};
	char *p = out;
	const char *end = out + LINEMAX;
	const char *cmd = commands[rnd () % NCOMMANDS];
	int i, n;
	if (!strcmp (cmd, "quit") && chance (80))
		cmd = "status";
	put (&p, end, "%s", cmd);
	if (!strcmp (cmd, "setmaster")) {
		static const char *const adrs[] = {
			"192.168.1.1", "10.0.0.1:27900", "master.example:0", "bad.host", "none", "",
			"host:65535", "250.1.1.1", "nonex"
		};
		static const char *const good[] = { "192.168.1.1", "10.0.0.1:27900", "250.1.1.1" };
		/* up to 12: past MAX_MASTERS, #1179.  A run of good addresses
		 * half the time, or the C stops at its first bad one. */
		int all_good = chance (50);
		n = (int) (rnd () % 13);
		for (i = 0; i < n; i++) {
			const char *a = all_good && (i < MAX_MASTERS || chance (70))
				? good[rnd () % (sizeof good / sizeof good[0])]
				: adrs[rnd () % (sizeof adrs / sizeof adrs[0])];
			put (&p, end, *a ? " %s" : " \"%s\"", a);
		}
	} else if (!strcmp (cmd, "god") || !strcmp (cmd, "noclip") || !strcmp (cmd, "kick") ||
		   !strcmp (cmd, "smite") || !strcmp (cmd, "user")) {
		if (chance (95))
			put (&p, end, " %d", pick_uid ());
		if (chance (8))
			put (&p, end, " extra");
	} else if (!strcmp (cmd, "give")) {
		static const char *const what[] = { "2", "5", "9", "1", "s", "n", "r", "h", "c", "x", "\"\"", "health" };
		put (&p, end, " %d", pick_uid ());
		if (chance (90))
			put (&p, end, " %s", what[rnd () % (sizeof what / sizeof what[0])]);
		if (chance (90))
			put (&p, end, " %d", odd_int ());
	} else if (!strcmp (cmd, "map")) {
		static const char *const maps[] = { "demo1", "village1", "missing", "../x", "\"\"" };
		n = (int) (rnd () % 4);
		if (n >= 1) {
			if (chance (8))
				/* longer than MAX_QPATH: truncated, then looked up */
				put (&p, end, " %.*s", 80, long_name);
			else
				put (&p, end, " %s", maps[rnd () % (sizeof maps / sizeof maps[0])]);
		}
		if (n >= 2)
			put (&p, end, " %s", chance (10) ? long_name + 1300 : "spot2");
		if (n >= 3)
			put (&p, end, " junk");
	} else if (!strcmp (cmd, "say")) {
		switch (rnd () % 9) {
		case 0: break;
		case 1: put (&p, end, " \"hello there\""); break;
		case 2: put (&p, end, " hello there"); break;
		case 3: put (&p, end, " \""); break;
		case 4:
			put (&p, end, " %s", chance (50) ? "\"" : "");
			for (i = 0; i < 1100 && p < end - 2; i++)
				*p++ = 'a' + i % 26;
			*p = 0;
			paths |= 1u << P_OVERLONG;
			break;
		case 5: put (&p, end, " \"unterminated"); break;
		case 6: put (&p, end, " %%s%%n \"x\""); break;
		default: put (&p, end, " gg %s", pick_name ()); break;
		}
	} else if (!strcmp (cmd, "serverinfo") || !strcmp (cmd, "localinfo")) {
		static const char *const keys[] = {
			"timelimit", "fraglimit", "hostname", "samelevel", "*cheats", "newkey", "\"\"", "maxfps"
		};
		n = chance (25) ? 0 : chance (15) ? (int) (rnd () % 4) : 2;
		for (i = 0; i < n; i++)
			put (&p, end, " %s", i == 0 ? keys[rnd () % (sizeof keys / sizeof keys[0])]
						  /* "10" may be the cvar's own value, which Cvar_SetQuick leaves alone */
						  : chance (25) ? "10" : values[rnd () % (sizeof values / sizeof values[0])]);
	} else if (!strcmp (cmd, "gamedir") || !strcmp (cmd, "sv_gamedir")) {
		static const char *const dirs[] = {
			"portals", "../up", "a/b", "a\\b", "c:", "siege", "\"\"", "x..y", "hw"
		};
		n = chance (30) ? 0 : chance (10) ? 2 : 1;
		for (i = 0; i < n; i++)
			put (&p, end, " %s", dirs[rnd () % (sizeof dirs / sizeof dirs[0])]);
	} else if (!strcmp (cmd, "floodprot")) {
		static const char *const args[] = { "0", "-1", "1", "4", "10", "11", "abc", "2147483647" };
		n = chance (20) ? 0 : chance (15) ? (int) (rnd () % 6) : 3;
		for (i = 0; i < n; i++)
			put (&p, end, " %s", args[rnd () % (sizeof args / sizeof args[0])]);
	} else if (!strcmp (cmd, "floodprotmsg")) {
		n = chance (30) ? 0 : chance (10) ? 2 : 1;
		for (i = 0; i < n; i++) {
			if (chance (15))
				put (&p, end, " \"%.300s\"", long_name);
			else
				put (&p, end, " \"%s\"", pick_name ());
		}
	} else if (chance (5)) {
		put (&p, end, " junk 1 2");
	}
}

static void cheat_edges (void)
{
	static const float edge[] = { 3e9f, -3e9f, 2147483648.0f, 0, -0.0f, INFINITY };
	int i, nan = fx.float_mode == 0 && chance (50);
	paths |= 1u << (nan ? P_NAN : P_CHEAT_EDGE);
	for (i = 0; i < MAX_CLIENTS; i++) {
		edict_t *e = EDICT (i + 1);
		float v = nan ? NAN : edge[rnd () % (fx.float_mode == 1 ? 5 : 6)];
		e->v.flags = e->v.movetype = e->v.items = v;
		svs.clients[i].old_v.health = v;
	}
}

/* masters_past's and fixed_1180's one command line, in place of the
 * generated ones, and fixed_1180's changes to the fixture */
static const char *forced_line;
static void (*forced_fix) (void);

static int guard_intact (void)
{
	const byte *g = (const byte *) master_store.guard;
	size_t i;
	for (i = 0; i < sizeof master_store.guard; i++)
		if (g[i] != GUARD_BYTE)
			return 0;
	return 1;
}

static void setup (void)
{
	int i;
	const char *name;
	static const int classes[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	static const float flags2[] = { 0, 65536, 524288, 589824, 65537, -65536 };

	memset (master_store.guard, GUARD_BYTE, sizeof master_store.guard);

	/* Every child forks from a parent that never runs this, so sv, svs,
	 * the edicts and the globals start zeroed. */
	paths = 0;
	file_count = 0;
	zcount = 0;
	ncommands_added = 0;
	for (i = 0; i < NCVARS; i++) {
		cvars[i].string = Z_Strdup (i == C_HOSTNAME ? "Hexenwail" : chance (50) ? "10" : "0.5");
		cvars[i].value = (float) atof (cvars[i].string);
		cvars[i].integer = (int) cvars[i].value;
		cvars[i].flags = chance (92) ? CVAR_REGISTERED : CVAR_NONE;
		if (chance (12))
			cvars[i].flags |= CVAR_ROM;
		if (chance (8))
			cvars[i].flags |= CVAR_LOCKED;
		cvars[i].callback = NULL;
		if (i != C_HOSTNAME) {
			cvars[i].flags |= CVAR_SERVERINFO | CVAR_CALLBACK;
			cvars[i].callback = serverinfo_callback;
		}
	}
	zcount = NCVARS;
	if (obs)
		obs->loglen = 0;

	fx.cheats = chance (60) ? 3 : 0;
	fx.frag_existing = chance (10) ? 1000 : chance (50) ? 0 : (int) (rnd () % 4);
	fx.write_fails = chance (10);
	fx.makepath_long = chance (5);
	fx.qc_moves = chance (40);
	fx.drop_moves = chance (40);
	fx.timelimit = chance (40) ? (float) (rnd () % 30) : odd_float ();
	fx.fraglimit = chance (40) ? (float) (rnd () % 50) : odd_float ();

	sv.edicts = EDICT (0);
	sv.num_edicts = NEDICTS;
	sv.state = chance (80) ? ss_active : ss_loading;
	q_strlcpy (sv.name, chance (90) ? "village1" : "", sizeof sv.name);
	sv.time = chance (70) ? (double) (rnd () % 4000) / 3.0 : odd_double (500);
	svs.stats.latched_active = chance (60) ? (double) (rnd () % 1000) / 997.0 : odd_double (0.5);
	svs.stats.latched_idle = chance (60) ? (double) (rnd () % 1000) / 991.0 : odd_double (0.5);
	svs.stats.latched_packets = odd_int ();
	svs.last_heartbeat = 123.5;
	q_strlcpy (svs.info, chance (60) ? "\\hostname\\test\\*gamedir\\portals" : "\\maxclients\\8",
		   sizeof svs.info);
	if (chance (5))
		memset (svs.info, 'i', sizeof svs.info - 8);
	q_strlcpy (localinfo, chance (50) ? "\\a\\1\\b\\2" : "", sizeof localinfo);
	net_local_adr.ip[0] = 127;
	net_local_adr.ip[3] = 1;
	net_local_adr.port = 26950;
	sv_redirected = (redirect_t) (rnd () % 3);
	dmMode.integer = chance (50) ? DM_SIEGE : (int) (rnd () % 3);

	for (i = 0; i < NPROGS; i++)
		globals[i].i = (int) rnd ();
	globals[G_TIME].f = 1.0f;
	sv_globals.time = &globals[G_TIME].f;
	sv_globals.self = &globals[G_SELF].i;
	sv_globals.ClientKill = &globals[G_CLIENTKILL].i;
	sv_globals.SmitePlayer = chance (85) ? &globals[G_SMITE].i : NULL;
	sv_globals.defLosses = chance (70) ? &globals[G_DEFLOSSES].f : NULL;
	sv_globals.attLosses = &globals[G_ATTLOSSES].f;
	globals[G_DEFLOSSES].f = odd_float ();
	globals[G_ATTLOSSES].f = odd_float ();

	fp_messages = chance (30) ? 0 : 4;
	fp_persecond = 4;
	fp_secondsdead = 10;
	q_strlcpy (fp_msg, chance (50) ? "" : "Stop flooding", sizeof fp_msg);
	sv_allow_cheats = chance (10);

	for (i = 0; i < MAX_CLIENTS; i++) {
		client_t *c = &svs.clients[i];
		edict_t *e = EDICT (i + 1);
		c->state = chance (35) ? cs_free : (client_state_t) (rnd () % 4);
		c->userid = chance (85) ? 100 + i : (int) (rnd () % 8) + 100;
		name = pick_name ();
		q_strlcpy (c->name, name, sizeof c->name);
		c->edict = e;
		c->spectator = chance (15);
		c->playerclass = classes[rnd () % 8];
		c->siege_team = (int) (rnd () % 4);
		c->old_v.health = chance (60) ? (float) (rnd () % 100) : odd_float ();
		c->old_v.flags2 = chance (70) ? flags2[rnd () % 6] : odd_float ();
		c->netchan.remote_address.ip[0] = chance (10) ? 250 : (byte) (10 + rnd () % 200);
		c->netchan.remote_address.ip[1] = (byte) rnd ();
		c->netchan.remote_address.ip[2] = (byte) rnd ();
		c->netchan.remote_address.ip[3] = (byte) rnd ();
		c->netchan.remote_address.port = (unsigned short) rnd ();
		c->netchan.frame_rate = chance (60) ? (float) (rnd () % 1000) / 7919.0f : odd_float ();
		c->netchan.drop_count = odd_int ();
		c->netchan.incoming_sequence = chance (10) ? 0 : odd_int ();
		snprintf (c->userinfo, sizeof c->userinfo, "\\name\\%s\\team\\%d", name, i % 3);
		e->v.frags = chance (70) ? (float) ((int) (rnd () % 60) - 10) : odd_float ();
		e->v.flags = chance (70) ? (float) (rnd () % 256) : odd_float ();
		e->v.movetype = chance (40) ? MOVETYPE_NOCLIP : chance (50) ? MOVETYPE_WALK : odd_float ();
		e->v.items = chance (70) ? (float) (rnd () % 512) : odd_float ();
		e->v.health = odd_float ();
	}
	host_client = &svs.clients[rnd () % MAX_CLIENTS];
	sv_player = chance (5) ? NULL : EDICT (rnd () % NEDICTS);

	if (chance (15))
		sv_logfile = fmemopen (file_buf[0], sizeof file_buf[0], "w");
	if (chance (15))
		sv_fraglogfile = fmemopen (file_buf[1], sizeof file_buf[1], "w");
	file_ptr[0] = sv_logfile;
	file_ptr[1] = sv_fraglogfile;
	file_count = 2;

	fx.ncmds = chance (70) ? 1 : chance (65) ? 2 : 3;
	for (i = 0; i < fx.ncmds; i++) {
		make_command (fx.line[i]);
		/* now and then the siege clock at its edge: a negative limit and a
		 * level time past the int range, the time left far past 0:00 */
		if (!strncmp (fx.line[i], "status", 6) && chance (25)) {
			fx.timelimit = chance (50) ? -256.0f : -1000.0f;
			sv.time = 3e9;
		}
		/* and the cheat and smite targets' floats at an edge: NaN, past
		 * the int range, or a health of zero */
		if ((!strncmp (fx.line[i], "god", 3) || !strncmp (fx.line[i], "noclip", 6) ||
		     !strncmp (fx.line[i], "give", 4) || !strncmp (fx.line[i], "smite", 5)) && chance (30))
			cheat_edges ();
	}
	if (forced_line) {
		fx.ncmds = 1;
		q_strlcpy (fx.line[0], forced_line, LINEMAX);
	}
	if (forced_fix)
		forced_fix ();
}

static void make_fixture (unsigned seed)
{
	memset (&fx, 0, sizeof fx);
	fx.seed = seed;
	fx.float_mode = (int) (seed % 3);
	rng_state = seed * 2654435761u + 0x9e3779b9u;
	if (!rng_state)
		rng_state = 1;
}

/* (int) floor (x) for an x whose floor is no int.  The C is undefined
 * there.  The IEEE build converts with cvttsd2si (INT_MIN); -ffast-math
 * lowers (int) floor to cvttsd2si and a compare, which steps INT_MIN down to
 * INT_MAX for x below the range.  So the -ffast-math oracle may differ on
 * these without a NaN. */
static int floor_out (double x)
{
	x = floor (x);
	return !(x >= -2147483648.0 && x <= 2147483647.0);
}

/* -ffast-math rewrites two of status's divisions by STATFRAMES as
 * multiplications: `(float) packets / 100' by 0.01f and `1000 * active / 100'
 * as `active * 10'.  On finite inputs the printed packets differ from
 * 6553606 up (and below -6553606), and the response time could at an
 * integer edge, so the -ffast-math oracle may differ there without a NaN. */
static int recip_differs (void)
{
	volatile float hundredth = 0.01f;
	volatile double ten = 10.0;
	char a[64], b[64];
	float p = (float) svs.stats.latched_packets;
	snprintf (a, sizeof a, "%5.2f", (double) (p / 100.0f));
	snprintf (b, sizeof b, "%5.2f", (double) (p * hundredth));
	if (strcmp (a, b))
		return 1;
	snprintf (a, sizeof a, "%a", (double) (float) (1000 * svs.stats.latched_active / 100));
	snprintf (b, sizeof b, "%a", (double) (float) (svs.stats.latched_active * ten));
	return strcmp (a, b) != 0;
}

#ifdef VM_CALLBACKS
extern int SV_TryOperatorCommand (xcommand_t command);
#endif

static int run_line (enum side side, const char *line)
{
	int i;
	logf_ ("> %s\n", line);
	tokenize (line);
	if (!argc_)
		return 0;
	if (!strcmp (argv_[0], "setmaster") && argc_ > MAX_MASTERS + 1)
		paths |= 1u << P_MASTERS_PAST;
	if (!strcmp (argv_[0], "status")) {
		/* the siege clock and losses: (int) floor (x) with x past the
		 * int range, NaN or infinite (see floor_out) */
		if (dmMode.integer == DM_SIEGE && sv_globals.defLosses &&
		    (floor_out ((double) (fx.timelimit * 60) - sv.time) ||
		     floor_out (*sv_globals.defLosses) || floor_out (*sv_globals.attLosses) ||
		     floor_out (fx.fraglimit) || floor_out (fx.fraglimit * 2)))
			paths |= 1u << P_FLOOR_RANGE;
		if (recip_differs ())
			paths |= 1u << P_RECIP;
		/* the time left below zero: the clock stops at 0:00 */
		if (dmMode.integer == DM_SIEGE && sv_globals.defLosses &&
		    floor ((double) (fx.timelimit * 60) - sv.time) < 0)
			paths |= 1u << P_SIEGE_PAST;
		for (i = 0; i < MAX_CLIENTS; i++)
			if (svs.clients[i].state == cs_spawned && !svs.clients[i].netchan.incoming_sequence)
				paths |= 1u << P_DROP_ZERO;
	}
	for (i = 0; i < ncommands_added; i++) {
		if (!strcmp (commands_added[i].name, argv_[0])) {
#ifdef VM_CALLBACKS
			if (side == RUST_SIDE)
				return SV_TryOperatorCommand (commands_added[i].fn);
#endif
			commands_added[i].fn ();
			return 0;
		}
	}
	logf_ ("unknown command %s\n", argv_[0]);
	return 0;
}

static void invoke (enum side side)
{
	int i;
	CALL (SV_InitOperatorCommands);
	for (i = 0; i < fx.ncmds; i++)
		CHECK (run_line (side, fx.line[i]) == 0);
}

static void snapshot (void)
{
	int i;
	if (!obs)
		return;
	obs->sv_hash = fnv (&sv, sizeof sv, 7);
	obs->localinfo_hash = fnv (localinfo, sizeof localinfo, 9);
	memcpy (obs->info, svs.info, sizeof obs->info);
	obs->last_heartbeat = svs.last_heartbeat;
	obs->host = client_index (host_client);
	obs->player = edict_index (sv_player);
	obs->logfile = file_label (sv_logfile);
	obs->fraglogfile = file_label (sv_fraglogfile);
	obs->cheats = sv_allow_cheats;
	memcpy (&obs->masters, &master_store, sizeof master_store);
	/* #1179: nothing past master_adr is written, on any side */
	if (!guard_intact ())
		obs->violation |= 1;
	for (i = 0; i < MAX_CLIENTS; i++) {
		memcpy (obs->head[i], &svs.clients[i], CL_HEAD);
		memcpy (obs->tail[i], (byte *) &svs.clients[i] + CL_TAIL, sizeof obs->tail[i]);
	}
	memcpy (obs->ents, arena, sizeof arena);
	for (i = 0; i < NPROGS; i++)
		obs->globals[i] = globals[i].i;
	for (i = 0; i < NCVARS; i++) {
		q_strlcpy (obs->cvar_string[i], cvars[i].string, LINEMAX);
		obs->cvar_value[i] = cvars[i].value;
		obs->cvar_integer[i] = cvars[i].integer;
		obs->cvar_flags[i] = cvars[i].flags;
	}
	obs->fp[0] = fp_messages;
	obs->fp[1] = fp_persecond;
	obs->fp[2] = fp_secondsdead;
	memcpy (obs->fp_msg, fp_msg, sizeof fp_msg);
	/* the fixture's paths, Sys_Quit's included */
	obs->truncated |= (int) (paths << 1);
}

enum { BY_SIGNAL = 1000 };
static int run_child (enum side side, struct observation *o)
{
	pid_t pid;
	int status;
	memset (o, 0, offsetof (struct observation, log) + 1);
	pid = fork ();
	CHECK (pid >= 0);
	if (!pid) {
		obs = o;
		setup ();
		invoke (side);
		snapshot ();
		leave (0);
	}
	CHECK (waitpid (pid, &status, 0) == pid);
	children++;
	if (WIFSIGNALED (status))
		return BY_SIGNAL + WTERMSIG (status);
	CHECK (WIFEXITED (status));
	return WEXITSTATUS (status);
}

static void first_difference (const char *a, const char *b)
{
	size_t i = 0, line = 0;
	while (a[i] && a[i] == b[i]) {
		if (a[i] == '\n')
			line = i + 1;
		i++;
	}
	fprintf (stderr, "first log difference:\n  C:    %.300s\n  Rust: %.300s\n", a + line, b + line);
}

/* everything but the call log; NULL when the two agree byte for byte */
static const char *differs_state (const struct observation *c, const struct observation *r)
{
	int i;
	if (c->fatal != r->fatal) return "fatal";
	if (c->sv_hash != r->sv_hash) return "sv";
	if (memcmp (c->info, r->info, sizeof c->info)) return "svs.info";
	if (c->localinfo_hash != r->localinfo_hash) return "localinfo";
	if (memcmp (&c->last_heartbeat, &r->last_heartbeat, sizeof c->last_heartbeat)) return "heartbeat";
	if (c->host != r->host) return "host_client";
	if (c->player != r->player) return "sv_player";
	if (c->logfile != r->logfile || c->fraglogfile != r->fraglogfile) return "log files";
	if (c->cheats != r->cheats) return "sv_allow_cheats";
	if (memcmp (&c->masters, &r->masters, sizeof c->masters)) return "master_adr";
	for (i = 0; i < MAX_CLIENTS; i++) {
		if (memcmp (c->head[i], r->head[i], CL_HEAD)) return "client head";
		if (memcmp (c->tail[i], r->tail[i], sizeof c->tail[i])) return "client tail";
	}
	if (memcmp (c->ents, r->ents, sizeof c->ents)) return "edicts";
	if (memcmp (c->globals, r->globals, sizeof c->globals)) return "progs globals";
	if (memcmp (c->cvar_string, r->cvar_string, sizeof c->cvar_string) ||
	    memcmp (c->cvar_value, r->cvar_value, sizeof c->cvar_value) ||
	    memcmp (c->cvar_integer, r->cvar_integer, sizeof c->cvar_integer) ||
	    memcmp (c->cvar_flags, r->cvar_flags, sizeof c->cvar_flags)) return "cvars";
	if (memcmp (c->fp, r->fp, sizeof c->fp) || memcmp (c->fp_msg, r->fp_msg, sizeof c->fp_msg))
		return "flood protection";
	return NULL;
}

/* everything a side leaves behind; NULL when the two agree byte for byte */
static const char *differs (const struct observation *c, const struct observation *r)
{
	if ((c->truncated & 1) || (r->truncated & 1)) return "a truncated log";
	if (c->loglen != r->loglen || memcmp (c->log, r->log, c->loglen)) return "call log";
	return differs_state (c, r);
}

/* HARNESS_DUMP=<dir>: a side's whole call log, for reading a difference */
static void dump (const char *side, unsigned seed, const struct observation *o)
{
	char path[512];
	FILE *f;
	if (!getenv ("HARNESS_DUMP"))
		return;
	snprintf (path, sizeof path, "%s/%s-%u.log", getenv ("HARNESS_DUMP"), side, seed);
	if ((f = fopen (path, "w"))) {
		fwrite (o->log, 1, o->loglen, f);
		fclose (f);
	}
}

/* The call log with the siege clock and losses entries blanked (floors),
 * and the packets and response time (recip): the log a side would leave if
 * those printed the same.  A CON entry ends at
 * "|\n" (its text may hold newlines), and `timeleft' is followed by its
 * seconds entry. */
static size_t mask_floors (const struct observation *o, char *out, int floors, int recip)
{
	const char *p = o->log, *end = o->log + o->loglen;
	size_t n = 0;
	int blank_next = 0;
	while (p < end) {
		const char *stop;
		int blank = blank_next;
		if (!strncmp (p, "CON ", 4)) {
			stop = memmem (p, (size_t) (end - p), "|\n", 2);
			stop = stop ? stop + 2 : end;
		} else {
			stop = memchr (p, '\n', (size_t) (end - p));
			stop = stop ? stop + 1 : end;
		}
		blank_next = 0;
		if (floors && !strncmp (p, "CON 0 timeleft ", 15))
			blank = blank_next = 1;
		else if (floors && (!strncmp (p, "CON 0 deflosses ", 16) || !strncmp (p, "CON 0 attlosses ", 16)))
			blank = 1;
		else if (recip && (!strncmp (p, "CON 0 packets/frame ", 20) ||
				   !strncmp (p, "CON 0 avg response time:", 24)))
			blank = 1;
		if (blank) {
			memcpy (out + n, "floor\n", 6);
			n += 6;
		} else {
			memcpy (out + n, p, (size_t) (stop - p));
			n += (size_t) (stop - p);
		}
		p = stop;
	}
	return n;
}

/* the -ffast-math side differs from the Rust in those entries and nowhere
 * else */
static int only_floors (const struct observation *f, const struct observation *r, int floors, int recip)
{
	static char mf[LOGMAX], mr[LOGMAX];
	size_t nf, nr;
	if (differs_state (f, r))
		return 0;
	nf = mask_floors (f, mf, floors, recip);
	nr = mask_floors (r, mr, floors, recip);
	return nf == nr && !memcmp (mf, mr, nf);
}

static int fastmath = 1;
static unsigned long long fast_cases[3], fast_differ[3];	/* by float_mode */
static unsigned long long fast_nan_cases, fast_nan_differ;	/* drew a NaN */
static unsigned long long fast_floor_cases, fast_floor_differ;	/* no NaN, floor range or reciprocal */

static void compare (unsigned seed)
{
	struct observation *c = shared, *r = shared + 1, *f = shared + 2;
	const char *what;
	int cs, rs, o;
	make_fixture (seed);
	phase = "operator commands";
	cs = run_child (C_SIDE, c);
	make_fixture (seed);
	rs = run_child (RUST_SIDE, r);
	what = cs != rs ? "exit status" : cs >= BY_SIGNAL ? NULL : differs (c, r);
	if (what) {
		fprintf (stderr, "C and Rust differ in %s (status %d / %d)\n", what, cs, rs);
		first_difference (c->log, r->log);
		dump ("c", seed, c);
		dump ("rust", seed, r);
		if (getenv ("HARNESS_MISMATCH_EXIT"))
			exit (42);
	}
	CHECK (!what);
	if (cs < BY_SIGNAL && rs < BY_SIGNAL && (c->violation || r->violation)) {
		fprintf (stderr, "#1179 invariant %d/%d at seed %u\n", c->violation, r->violation, seed);
		phase = "#1179 setmaster past MAX_MASTERS";
		CHECK (0);
	}
	if (fastmath) {
		int fs, nan = (c->truncated >> 1) & (1u << P_NAN);
		int floors = (c->truncated >> 1) & (1u << P_FLOOR_RANGE);
		int recip = (c->truncated >> 1) & (1u << P_RECIP);
		int range = !nan && (floors || recip);
		make_fixture (seed);
		fs = run_child (FAST_SIDE, f);
		phase = "#1179 setmaster past MAX_MASTERS, -ffast-math C";
		CHECK (fs >= BY_SIGNAL || !f->violation);
		phase = "operator commands";
		fast_cases[fx.float_mode]++;
		fast_nan_cases += !!nan;
		fast_floor_cases += !!range;
		if (fs != rs || (fs < BY_SIGNAL && differs (f, r))) {
			fast_differ[fx.float_mode]++;
			fast_nan_differ += !!nan;
			fast_floor_differ += !!range;
			if (getenv ("HARNESS_SHOW_FAST")) {
				const char *w = fs != rs ? "exit status" : differs (f, r);
				printf ("fast %u: %s\n", seed, w);
				if (!strcmp (w, "call log"))
					first_difference (f->log, r->log);
				dump ("fast", seed, f);
				dump ("rust", seed, r);
			}
			phase = "-ffast-math C on a fixture without NaN, or past the siege floors";
			CHECK (nan || (range && fs == rs && fs < BY_SIGNAL && only_floors (f, r, floors, recip)));
		}
	}
	comparisons++;
	if (cs >= BY_SIGNAL)
		signals++;
	else
		for (o = 0; o < NOUTCOMES; o++)
			if (memmem (c->log, c->loglen, outcome[o], strlen (outcome[o])))
				outcome_count[o]++;
	for (o = 0; o < P_COUNT; o++)
		if ((c->truncated >> 1) & (1u << o))
			path_count[o]++;
	if (cs)
		fatals++;
}

/* #1179, per side: setmaster with ten good addresses keeps the first
 * MAX_MASTERS, pings each once, warns about the other two, resets the
 * heartbeat clock, and writes nothing past master_adr.  Before the fix the
 * C wrote the ninth and tenth into the guard and the port aborted. */
static unsigned long long masters_past_checked;
static void masters_past (void)
{
	static const enum side sides[] = { C_SIDE, RUST_SIDE, FAST_SIDE };
	static const char *const side_name[] = { "C", "Rust", "-ffast-math C" };
	struct observation *o = shared;
	size_t k;
	for (k = 0; k < sizeof sides / sizeof sides[0]; k++) {
		const char *p;
		int st, pings = 0, j;
		make_fixture (77);
		memset (o, 0, sizeof *o);
		forced_line = "setmaster 1.1.1.1 1.1.1.2 1.1.1.3 1.1.1.4 1.1.1.5 1.1.1.6 1.1.1.7 "
			      "1.1.1.8 1.1.1.9 1.1.1.10";
		st = run_child (sides[k], o);
		forced_line = NULL;
		for (p = o->log; (p = strstr (p, "NET_SendPacket")); p++)
			pings++;
		if (st != 0 || o->violation || pings != MAX_MASTERS ||
		    !strstr (o->log, "Only 8 master servers; ignoring the other 2.") ||
		    o->last_heartbeat != -99999)
			goto fail;
		/* the stub parses into ip[3] 9 and no port: all eight set, the
		 * port defaulted */
		for (j = 0; j < MAX_MASTERS; j++)
			if (o->masters.adr[j].ip[3] != 9 ||
			    o->masters.adr[j].port != (unsigned short) ShortSwap (PORT_MASTER))
				goto fail;
		masters_past_checked++;
		continue;
	fail:
		fprintf (stderr, "#1179 invariant: %s side, setmaster with ten addresses: exit %d, "
			 "guard %s, %d pings, warning %s, heartbeat %g\n", side_name[k], st,
			 o->violation ? "WRITTEN" : "intact", pings,
			 strstr (o->log, "master servers; ignoring") ? "printed" : "missing",
			 o->last_heartbeat);
		fprintf (stderr, "its call log:\n%.1500s\n", o->log);
		phase = "#1179 setmaster past MAX_MASTERS";
		CHECK (0);
	}
}

/* ---- #1180, per side: each fix holds on the C, the Rust and the
 * -ffast-math C alike.  Every case below failed on all three before. ---- */

enum { KICK_SELF = 4242 };

/* the fixture under every case: no QuakeC or drop moving the globals, no
 * siege progs, client 2 spawned as userid 102 and client 5 a bystander */
static void fix_quiet (void)
{
	int i;
	fx.qc_moves = fx.drop_moves = 0;
	dmMode.integer = 0;
	for (i = 0; i < MAX_CLIENTS; i++)
		svs.clients[i].userid = 200 + i;
	svs.clients[2].state = cs_spawned;
	svs.clients[2].userid = 102;
	svs.clients[5].state = cs_spawned;
	svs.clients[5].userid = 105;
	globals[G_SELF].i = KICK_SELF;
	globals[G_TIME].f = 1.0f;
}
static void fix_kick_null (void)	{ fix_quiet (); sv_player = NULL; }
static void fix_kick_bystander (void)	{ fix_quiet (); sv_player = EDICT (6); }
static void fix_cvar (int i, unsigned flags)
{
	fix_quiet ();
	cvars[i].string = Z_Strdup ("10");
	cvars[i].value = 10;
	cvars[i].integer = 10;
	cvars[i].flags = flags;
	cvars[i].callback = serverinfo_callback;
	q_strlcpy (svs.info, "\\hostname\\test", sizeof svs.info);
}
static void fix_rom (void)	{ fix_cvar (C_TIMELIMIT, CVAR_REGISTERED | CVAR_SERVERINFO | CVAR_ROM); }
static void fix_locked (void)	{ fix_cvar (C_SAMELEVEL, CVAR_REGISTERED | CVAR_SERVERINFO | CVAR_LOCKED); }
static void fix_settable (void)	{ fix_cvar (C_FRAGLIMIT, CVAR_REGISTERED | CVAR_SERVERINFO | CVAR_CALLBACK); }
static void fix_flood_off (void) { fix_quiet (); fp_messages = 0; }
static void fix_siege (float limit, double time)
{
	fix_quiet ();
	dmMode.integer = DM_SIEGE;
	sv_globals.defLosses = &globals[G_DEFLOSSES].f;
	fx.timelimit = limit;
	sv.time = time;
}
static void fix_siege_left (void)	{ fix_siege (10, 125); }	/* 475 s */
static void fix_siege_pad (void)	{ fix_siege (10, 55); }		/* 545 s */
static void fix_siege_past (void)	{ fix_siege (1, 125); }		/* -65 s */

static int has (const struct observation *o, const char *text)
{
	return memmem (o->log, o->loglen, text, strlen (text)) != NULL;
}
static int info_has (const struct observation *o, const char *pair)
{
	return strstr (o->info, pair) != NULL;
}
static int cvar_is (const struct observation *o, int i, const char *string, int integer)
{
	return !strcmp (o->cvar_string[i], string) && o->cvar_value[i] == (float) integer &&
		o->cvar_integer[i] == integer;
}
/* "ServerAdmin: " and then n letters a, b, c, ..., to the client */
static int said_letters (const struct observation *o, int n)
{
	static const char head[] = "SV_ClientPrintf 2 3 ServerAdmin: ";
	const char *p = memmem (o->log, o->loglen, head, sizeof head - 1);
	int i;
	if (!p)
		return 0;
	p += sizeof head - 1;
	for (i = 0; i < n; i++)
		if (p[i] != 'a' + i % 26)
			return 0;
	return p[n] == '\n';
}

static int kick_holds (const struct observation *o)
{
	return has (o, "SV_DropClient 2\n") && !has (o, "PR_ExecuteProgram") &&
		o->globals[G_SELF] == KICK_SELF && o->globals[G_TIME] == 0x3f800000;
}
static int rom_holds (const struct observation *o)
{
	return has (o, "-> read-only") && cvar_is (o, C_TIMELIMIT, "10", 10) &&
		info_has (o, "\\timelimit\\10") && !info_has (o, "\\timelimit\\25") &&
		has (o, "SV_BroadcastCommand fullserverinfo");
}
static int locked_holds (const struct observation *o)
{
	return has (o, "-> read-only") && cvar_is (o, C_SAMELEVEL, "10", 10) &&
		info_has (o, "\\samelevel\\10") && !info_has (o, "\\samelevel\\3");
}
static int settable_holds (const struct observation *o)
{
	return has (o, "-> set") && cvar_is (o, C_FRAGLIMIT, "25", 25) &&
		(o->cvar_flags[C_FRAGLIMIT] & CVAR_CHANGED) && has (o, "SV_Callback_Serverinfo 1") &&
		info_has (o, "\\fraglimit\\25");
}
static int say_open_holds (const struct observation *o)
{
	return has (o, "SV_ClientPrintf 2 3 ServerAdmin: abc\n") &&
		has (o, "SV_ClientPrintf 5 3 ServerAdmin: abc\n");
}
static int say_closed_holds (const struct observation *o)
{
	return has (o, "SV_ClientPrintf 2 3 ServerAdmin: abc\n");
}
static int say_cut_holds (const struct observation *o)
{
	/* q_strlcat keeps 1023 bytes: the 13 of the prefix, 1010 letters */
	return said_letters (o, 1023 - 13);
}
static int flood_holds (const struct observation *o)
{
	return has (o, "No floodprots enabled.") && !has (o, "Usage: floodprot");
}
static int siege_left_holds (const struct observation *o)
{
	return has (o, "CON 0 timeleft         : 7:|\nCON 0 55\n|");
}
static int siege_pad_holds (const struct observation *o)
{
	return has (o, "CON 0 timeleft         : 9:|\nCON 0 05\n|");
}
static int siege_past_holds (const struct observation *o)
{
	return has (o, "CON 0 timeleft         : 0:|\nCON 0 00\n|");
}

static char say_cut_line[LINEMAX];
static unsigned long long fixed_1180_checked;
static void fixed_1180 (void)
{
	static const struct {
		const char *name, *line;
		void (*fix) (void);
		int (*holds) (const struct observation *);
	} cases[] = {
		{ "kick with no sv_player runs no ClientKill", "kick 102", fix_kick_null, kick_holds },
		{ "kick runs no ClientKill on a bystander", "kick 102", fix_kick_bystander, kick_holds },
		{ "serverinfo keeps a read-only cvar", "serverinfo timelimit 25", fix_rom, rom_holds },
		{ "serverinfo keeps a locked cvar", "serverinfo samelevel 3", fix_locked, locked_holds },
		{ "serverinfo sets a cvar's integer and runs its callback", "serverinfo fraglimit 25",
		  fix_settable, settable_holds },
		{ "say \"abc keeps the c", "say \"abc", fix_quiet, say_open_holds },
		{ "say \"abc\" loses the quote", "say \"abc\"", fix_quiet, say_closed_holds },
		{ "say cut at 1023 bytes keeps its last letter", say_cut_line, fix_quiet, say_cut_holds },
		{ "floodprot with protection off prints no usage", "floodprot", fix_flood_off, flood_holds },
		{ "siege time left 475 s is 7:55", "status", fix_siege_left, siege_left_holds },
		{ "siege time left 545 s is 9:05", "status", fix_siege_pad, siege_pad_holds },
		{ "siege time left past the limit is 0:00", "status", fix_siege_past, siege_past_holds },
	};
	static const enum side sides[] = { C_SIDE, RUST_SIDE, FAST_SIDE };
	static const char *const side_name[] = { "C", "Rust", "-ffast-math C" };
	struct observation *o = shared;
	size_t n, k;
	int i;

	q_strlcpy (say_cut_line, "say \"", sizeof say_cut_line);
	for (i = 0; i < 1100; i++)
		say_cut_line[5 + i] = (char) ('a' + i % 26);
	say_cut_line[5 + i] = 0;

	for (n = 0; n < sizeof cases / sizeof cases[0]; n++) {
		for (k = 0; k < sizeof sides / sizeof sides[0]; k++) {
			int st;
			make_fixture (1180);
			memset (o, 0, sizeof *o);
			forced_line = cases[n].line;
			forced_fix = cases[n].fix;
			st = run_child (sides[k], o);
			forced_line = NULL;
			forced_fix = NULL;
			if (st == 0 && !(o->truncated & 1) && cases[n].holds (o)) {
				fixed_1180_checked++;
				continue;
			}
			fprintf (stderr, "#1180 invariant: %s side, %s: exit %d; its call log:\n%.2500s\n",
				 side_name[k], cases[n].name, st, o->log);
			phase = "#1180 operator command fixes";
			CHECK (0);
		}
	}
}

/* ---- #1149, per side: restart is registered and does nothing.  On master
 * every case failed on all three sides with "unknown command restart".
 * restart is not among the generated commands: a longer table shifts every
 * seed's draws, and three mutants that 3,000 seeds kill today then survive.
 * These cases run every line of it, coverage pass included. ---- */

/* the call log ends at the command line itself: no engine call at all */
static int restart_line;
static int restart_holds (const struct observation *o)
{
	static const char *const tails[] = {
		"> restart restore\n", "> restart\n", "> restart a \"b c\" 1\n"
	};
	const char *tail = tails[restart_line];
	size_t n = strlen (tail);
	return has (o, "Cmd_AddCommand restart\n") && !has (o, "unknown command") &&
		o->loglen >= n && !memcmp (o->log + o->loglen - n, tail, n) &&
		o->globals[G_SELF] == KICK_SELF && o->globals[G_TIME] == 0x3f800000;
}

static unsigned long long fixed_1149_checked;
static void fixed_1149 (void)
{
	static const char *const lines[] = { "restart restore", "restart", "restart a \"b c\" 1" };
	static const enum side sides[] = { C_SIDE, RUST_SIDE, FAST_SIDE };
	static const char *const side_name[] = { "C", "Rust", "-ffast-math C" };
	struct observation *o = shared;
	size_t k;
	int n;

	for (n = 0; n < (int) (sizeof lines / sizeof lines[0]); n++) {
		for (k = 0; k < sizeof sides / sizeof sides[0]; k++) {
			int st;
			make_fixture (1149);
			memset (o, 0, sizeof *o);
			forced_line = lines[n];
			forced_fix = fix_quiet;
			restart_line = n;
			st = run_child (sides[k], o);
			forced_line = NULL;
			forced_fix = NULL;
			if (st == 0 && !(o->truncated & 1) && restart_holds (o)) {
				fixed_1149_checked++;
				continue;
			}
			fprintf (stderr, "#1149 invariant: %s side, \"%s\": exit %d; its call log:\n%.2500s\n",
				 side_name[k], lines[n], st, o->log);
			phase = "#1149 quiet restart";
			CHECK (0);
		}
	}
}

/* A live operator's mix, for the CPU budget: no recording. */
static double bench (enum side side)
{
	static const char *const lines[] = {
		"status", "serverinfo", "serverinfo hostname \"my server\"", "localinfo k v",
		"say \"hello everybody\"", "kick 9999", "smite 9999", "user 101", "god 102",
		"noclip 103", "give 104 h 100", "floodprot 4 4 10", "floodprotmsg \"no\"",
		"sv_gamedir hw", "gamedir", "heartbeat", "map missing"
	};
	clock_t start;
	int i, j, n = (int) (sizeof lines / sizeof lines[0]);
	make_fixture (5);
	logging = 0;
	setup ();
	sv_redirected = RD_NONE;
	CALL (SV_InitOperatorCommands);
	start = clock ();
	for (i = 0; i < 4000; i++) {
		zcount = NCVARS;
		svs.info[0] = 0;
		localinfo[0] = 0;
		sv_redirected = (redirect_t) (i & 1);
		for (j = 0; j < n; j++)
			CHECK (run_line (side, lines[j]) == 0);
	}
	logging = 1;
	return (double) (clock () - start) / CLOCKS_PER_SEC;
}

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	PR_ExecuteProgram (fnum, name);
	return fault_at (name, obs ? obs->loglen : 0);
}

int SV_TryDropClient (client_t *cl)
{
	if (fault_at (cl->spectator ? "SpectatorDisconnect" : "ClientDisconnect", obs ? obs->loglen : 0))
		return 1;
	SV_DropClient (cl);
	return 0;
}

int SV_TrySendMessagesToAll (void)
{
	SV_SendMessagesToAll ();
	return fault_at ("SV_SendMessagesToAll", obs ? obs->loglen : 0);
}

int SV_TrySpawnServer (const char *server, const char *startspot)
{
	if (fault_at ("SV_SpawnServer", obs ? obs->loglen : 0))
		return 1;
	SV_SpawnServer (server, startspot);
	return 0;
}

static void check_routes (void)
{
	static const struct { const char *line, *fault; } cases[] = {
		{ "smite 102", "SmitePlayer" }, { "kick 102", "ClientDisconnect" },
		{ "kick 102", "SpectatorDisconnect" },
		{ "map demo1", "SV_SendMessagesToAll" }, { "map demo1", "SV_SpawnServer" },
	};
	make_fixture (2);
	setup ();
	SV_InitOperatorCommands ();
	sv_globals.SmitePlayer = &globals[G_SMITE].i;
	fx.qc_moves = 0;
	globals[G_SELF].i = 0;
	svs.clients[0].userid = 102;
	svs.clients[0].state = cs_spawned;
	svs.clients[0].old_v.health = 100;
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		obs->loglen = 0;
		svs.clients[0].spectator = i == 2;
		fault_target = cases[i].fault;
		int status = run_line (RUST_SIDE, cases[i].line);
		if (i == 0) {
			/* Only successful smites restore the previous self. */
			CHECK (globals[G_SELF].i == EDICT_TO_PROG (svs.clients[0].edict));
		} else if (i == 1 || i == 2) {
			CHECK (svs.clients[0].state == cs_spawned);
			CHECK (strstr (obs->log, "You were kicked from the game") != NULL);
		} else if (i == 4)
			CHECK (strstr (obs->log, "SV_SendMessagesToAll") != NULL);
		check_cancelled (status, obs->loglen);
	}
}

static void check_failures (void)
{
	/* Like the differential runs, start from the parent's zeroed storage. */
	int status;
	pid_t child = fork ();
	CHECK (child >= 0);
	if (!child) {
		obs = shared;
		check_routes ();
		_exit (0);
	}
	CHECK (waitpid (child, &status, 0) == child && WIFEXITED (status) && !WEXITSTATUS (status));
}
#endif

int main (int argc, char **argv)
{
	unsigned seed, cases = argc > 1 ? (unsigned) atoi (argv[1]) : 6000;
	int k;
	double c, r, fm;

	if (getenv ("HARNESS_FASTMATH") && !strcmp (getenv ("HARNESS_FASTMATH"), "0"))
		fastmath = 0;

	phase = "facts layout";
	CHECK (SvCcmdsHw_TargetFactsSize () == SvCcmdsHw_RustFactsSize ());
	memset (long_name, 'L', sizeof long_name - 1);
	shared = mmap (NULL, 3 * sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK (shared != MAP_FAILED);

#ifdef VM_CALLBACKS
	check_failures ();
#endif
	masters_past ();
	fixed_1180 ();
	fixed_1149 ();
	for (seed = 1; seed <= cases; seed++)
		compare (seed);

	printf ("sv_ccmds_hw differential harness (hwsv): PASS (%llu cases, %llu children, %llu ended "
		"in Sys_Quit on both sides, %llu crashed alike, %llu sides kept 8 of 10 masters, "
		"%llu #1180 checks held, %llu #1149 checks held)\n",
		comparisons, children, fatals, signals, masters_past_checked, fixed_1180_checked,
		fixed_1149_checked);
	for (k = 0; k < NOUTCOMES; k++)
		printf ("  reached \"%s\": %llu\n", outcome[k], outcome_count[k]);
	for (k = 0; k < P_COUNT; k++)
		printf ("  path %s: %llu\n", path_name[k], path_count[k]);
	if (fastmath)
		printf ("  -ffast-math C differs from the Rust in %llu of %llu cases that drew a NaN, "
			"%llu of %llu without a NaN where status floors past the int range or divides by "
			"the reciprocal (in those lines only), and none of "
			"the other %llu; %llu of %llu NaN-mode, %llu of %llu finite, %llu of %llu "
			"infinity-without-NaN\n",
			fast_nan_differ, fast_nan_cases, fast_floor_differ, fast_floor_cases,
			comparisons - fast_nan_cases - fast_floor_cases, fast_differ[0], fast_cases[0],
			fast_differ[1], fast_cases[1], fast_differ[2], fast_cases[2]);
	munmap (shared, 3 * sizeof *shared);

	phase = "floors";
	for (k = 0; k < NOUTCOMES; k++) {
		if (outcome_count[k] < 1)
			fprintf (stderr, "never reached \"%s\"\n", outcome[k]);
		CHECK (outcome_count[k] >= 1);
	}
	for (k = 0; k < P_COUNT; k++)
		CHECK (path_count[k] >= 1);

	if (getenv ("HARNESS_SKIP_BENCH")) {
		printf ("RESULT: PASS (bench skipped)\n");
		return 0;
	}
	phase = "CPU budget";
	obs = NULL;
	c = bench (C_SIDE);
	r = bench (RUST_SIDE);
	fm = bench (FAST_SIDE);
	r += bench (RUST_SIDE);
	c += bench (C_SIDE);
	fm += bench (FAST_SIDE);
	printf ("CPU C %.3fs Rust %.3fs (%.3fx), -O2 -ffast-math C %.3fs (Rust %.3fx of it)\n",
		c, r, r / c, fm, r / fm);
	CHECK (c > 0 && r > 0 && r <= 2 * c);
	printf ("RESULT: PASS\n");
	return 0;
}
