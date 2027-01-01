/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Shared fixture driver for the client command half of HexenWorld's
 * sv_user.c. gen_fixtures.c selects the C builds. Otherwise this links
 * only the production Rust commands and their real target adapter.
 *
 * Every engine function they call is a recorder here.  It appends its name,
 * its arguments and a digest of the live client and player state to a call
 * log, then does what the engine's does to the state read afterwards: the
 * tokenizer tokenizes, FS_OpenFile opens an in-memory file, the info
 * functions edit the info string, SV_DropClient makes the client a zombie,
 * PR_ExecuteProgram may move host_client and sv_player.  The message
 * readers and writers and the sizebuf are the real Rust ones (msg_io,
 * sizebuf), shared by both sides.
 *
 * A fresh child per case snapshots the ordered call log, every client
 * (except untouched packet entity frames), edicts, globals and cursors.
 * Record fatal exits and crash signals too. Fold each seed's cases in
 * order, after checking pointer identities and server immutability.
 */
#define _GNU_SOURCE
#include "quakedef.h"
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef GENERATOR
#define ORACLE(p) \
	void p##SV_ExecuteUserCommand (const char *s); \
	void p##SV_ExecuteClientMessage (client_t *cl); \
	void p##SV_UserInit (void);
ORACLE (c_)
ORACLE (f_)
enum side { PRIMARY, FAST_SIDE };
#define CALL(f, ...) (side == PRIMARY ? c_##f : f_##f) (__VA_ARGS__)
#else
enum side { PRIMARY };
#define CALL(f, ...) f (__VA_ARGS__)
int ServerLayoutMatches (void);
#endif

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
#ifndef GENERATOR
#include "sv_effect_pool.inc"
#endif
server_static_t	svs;
client_t	*host_client;
edict_t		*sv_player;
double		realtime;
movevars_t	movevars;
dprograms_t	*progs;
sv_globals_t	sv_globals;
func_t		SpectatorConnect;
sizebuf_t	net_message;
int		fp_messages, fp_persecond, fp_secondsdead, file_from_pak;
char		fp_msg[255];
#define CVAR(n, s)	cvar_t n = {#n, s, CVAR_NONE}
CVAR(dmMode, "0"); CVAR(sv_maxspeed, "360"); CVAR(allow_download, "1");
CVAR(allow_download_skins, "1"); CVAR(allow_download_models, "1");
CVAR(allow_download_sounds, "1"); CVAR(allow_download_maps, "1");
#ifdef GENERATOR
CVAR(cl_rollspeed, "200"); CVAR(cl_rollangle, "2.0"); CVAR(sv_spectalk, "1");
CVAR(sv_allowtaunts, "1");
#else
extern cvar_t sv_spectalk, sv_allowtaunts;
#endif

/* ---- fixture storage ---- */
enum { NEDICTS = 80, NPROGS = 96, LOGMAX = 1 << 19, MSGMAX = 4096, NFILES = 8 };
/* two float fields past entvars: "gravity" and "maxspeed" */
#define ESIZE	((int)((sizeof (edict_t) + 8 + 15) & ~15))
static _Alignas(16) byte arena[NEDICTS * ESIZE];
#define EDICT(n)	((edict_t *)(arena + (size_t)(n) * ESIZE))
#define EXTRA(e)	((float *)((byte *)(e) + sizeof (edict_t)))
static dprograms_t progs_header;
static union { float f; int i; } globals[NPROGS];
static byte net_buf[MSGMAX];

static const char *const strings[] = {
	"", "info_player_start", "info_player_deathmatch", "player", "light", "info_player_start ",
	"Info_player_start", "worldspawn"
};
#define NSTRINGS	((int)(sizeof strings / sizeof strings[0]))
static const char *engine_strings[64];
static int engine_count;

static const char *const model_names[] = {
	"", "maps/demo1.bsp", "*1", "models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl",
	"models/assassin.mdl", "models/succubus.mdl", "models/ball.mdl", "progs/x.mdl"
};
static const char *const sound_names[] = {
	"", "weapons/vorpswng.wav", "misc/null.wav", "hydra/tent.wav", "hydra/swim.wav", "fx/quake.wav"
};
static char long_name[1400];

/* the in-memory files FS_OpenFile can open */
struct file_entry { const char *name; int len; long declared; int pak; };
static struct file_entry files[NFILES];
static byte file_data[NFILES][5000];

/* ---- fixture ---- */
enum kind { UCMD, CLIENTMSG, USERINIT, NKINDS };
static const char *const kind_name[NKINDS] = { "string command", "client message", "user init" };

struct fixture {
	enum kind kind;
	unsigned seed;
	int float_mode;			/* 0 any, 1 finite only, 2 no NaN */
	int host, cl, max_edicts, move_client, no_gravity, no_maxspeed, drop_zombie;
	int redirect_movevars;
	char text[MSGMAX];		/* UCMD's command line */
	int msglen;			/* CLIENTMSG's packet */
	byte msg[MSGMAX];
};
static struct fixture fx;

/* the commands the generator picks */
static const char *const commands[] = {
	"new", "modellist", "soundlist", "prespawn", "spawn", "begin", "drop", "pings", "rate",
	"kill", "msg", "say", "say_team", "setinfo", "serverinfo", "download", "nextdl", "ptrack",
	"NEW", "", "bogus", "say_teamx", "spawnx"
};
#define NCOMMANDS	((int)(sizeof commands / sizeof commands[0]))

/* ---- observation ---- */
#define CL_HEAD		offsetof (client_t, frames)
#define CL_TAIL		offsetof (client_t, download)
struct observation {
	int fatal, truncated;
	size_t loglen;
	char log[LOGMAX];
	unsigned long long input;
	char info[MAX_SERVERINFO_STRING];
	int spawncount;
	ptrdiff_t host, player;
	int readcount, badread;
	byte head[MAX_CLIENTS][CL_HEAD];
	double senttime[MAX_CLIENTS][UPDATE_BACKUP];
	float ping[MAX_CLIENTS][UPDATE_BACKUP];
	byte tail[MAX_CLIENTS][sizeof (client_t) - CL_TAIL];
	long download_pos[MAX_CLIENTS];
	byte ents[NEDICTS * ESIZE];
	int globals[NPROGS];
	char fp_msg[255];
	int file_from_pak;
	unsigned paths;
	int violation;
};
static struct observation *obs, *shared;
static const char *phase;
static unsigned long long comparisons, fatals, signals, sv_before;
static unsigned long long kind_count[NKINDS], kind_fatal[NKINDS];
static int logging = 1;

/* Outcomes required in both audit and replay. */
static const char *const outcome[] = {
	"different level", "already spawned", "Invalid soundlist index", "Invalid modellist index",
	"Bad user command", "badread", "unknown command char", "Getting effect", "SV_ReplayCommands",
	"SV_LinkEdict", "Downloading ", "Couldn't download", "FS_OpenFile", "FloodProt: You",
	"FloodProt: custom", "more seconds", "speaks!", "Can't suicide", "ClientKill", "dropped",
	"Invalid client to track", "Current rate is", "Net rate set", "Current msg level",
	"Msg level set", "User info settings", "usage: setinfo", "Info_SetValueForKey",
	"SV_ExtractFromUserinfo", "Info_Print svs.info", "SpectatorConnect", "PutClientInServer",
	"cmd spawn", "cmd prespawn", "skins", "fullserverinfo", "SV_FullClientUpdate",
	"SV_CalcPing", "SV_SendEffect", "Cvar_RegisterVariable sv_allowtaunts", "EDICT_NUM",
	"SV_Error", "Sys_Error", "SV_DropClient", "GetEdictFieldValue gravity -> 0",
	"GetEdictFieldValue maxspeed -> 1", "PR_ExecuteProgram", "SV_ClientPrintf"
};
#define NOUTCOMES	((int)(sizeof outcome / sizeof outcome[0]))
static unsigned long long outcome_count[NOUTCOMES];
/* paths only visible in the final state, reported by the child */
enum { P_SOUND_FULL, P_MODEL_FULL, P_MODEL_PAST, P_PRESPAWN_NEG, P_OVERFLOW, P_NEXT_DONE,
       P_DL_TRUNC, P_NAN, P_COUNT };
static const char *const path_name[P_COUNT] = {
	"full sound precache", "full model precache, chunked", "classic list past the precache",
	"negative prespawn index", "message overflow", "download finished", "premature EOF",
	"NaN fixture"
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

/* The only non-null pointers in the client slices besides download are
 * immutable and tied to the slot. Check them before omitting addresses. */
#define ED_OFF offsetof (client_t, edict)
#define MSG_OFF offsetof (client_t, netchan.message.data)
static void check_pointers (const client_t *c)
{
	CHECK (c->edict == EDICT (client_index (c) + 1));
	CHECK (c->netchan.message.data == c->netchan.message_buf);
}

/* The live state a recorder sees: who host_client and sv_player are, and
 * hashes of host_client (all but its frames) and of the player's edict. */
static void state (const char *what)
{
	unsigned long long h;
	if (!obs || !logging)
		return;
	const byte *p = (const byte *) host_client;
	check_pointers (host_client);
	h = fnv (p, ED_OFF, 0xcbf29ce484222325ULL);
	h = fnv (p + ED_OFF + sizeof (edict_t *), CL_HEAD - ED_OFF - sizeof (edict_t *), h);
	h = fnv (p + CL_TAIL + sizeof (FILE *), MSG_OFF - CL_TAIL - sizeof (FILE *), h);
	h = fnv (p + MSG_OFF + sizeof (byte *), sizeof (client_t) - MSG_OFF - sizeof (byte *), h);
	logf_ ("%s | host %d player %d msg %d/%d%s hash %016llx player %016llx\n", what,
	       client_index (host_client), edict_index (sv_player),
	       host_client->netchan.message.cursize, host_client->netchan.message.maxsize,
	       host_client->netchan.message.overflowed ? " overflowed" : "", h,
	       fnv (sv_player, ESIZE, 1));
}

static void snapshot (void)
{
	int i;
	if (!obs)
		return;
	CHECK (sv_before == fnv (&sv, sizeof sv, 7));
	obs->paths = paths;
	if (fx.kind == UCMD)
		obs->input = fnv (fx.text, strlen (fx.text) + 1, fx.seed);
	else
		obs->input = fnv (fx.msg, fx.msglen, fx.seed);
	memcpy (obs->info, svs.info, sizeof obs->info);
	obs->spawncount = svs.spawncount;
	obs->host = host_client ? client_index (host_client) : -1;
	obs->player = edict_index (sv_player);
	obs->readcount = msg_readcount;
	obs->badread = msg_badread;
	for (i = 0; i < MAX_CLIENTS; i++) {
		client_t *c = &svs.clients[i];
		int k;
		check_pointers (c);
		memcpy (obs->head[i], c, CL_HEAD);
		memset (obs->head[i] + ED_OFF, 0, sizeof c->edict);
		/* only a client message's client has frames set; the rest stay
		 * zero, and reading them would map 2048 pages per child */
		for (k = 0; k < UPDATE_BACKUP && fx.kind == CLIENTMSG && i == fx.cl; k++) {
			obs->senttime[i][k] = c->frames[k].senttime;
			obs->ping[i][k] = c->frames[k].ping_time;
		}
		memcpy (obs->tail[i], (byte *) c + CL_TAIL, sizeof obs->tail[i]);
		const size_t data_size = sizeof c->netchan.message.data;
		memset (obs->tail[i] + MSG_OFF - CL_TAIL, 0, data_size);
		/* the FILE pointer by its read position */
		memset (obs->tail[i], 0, sizeof (FILE *));
		obs->download_pos[i] = c->download ? ftell (c->download) : -1;
		if (c->download && !obs->tail[i][0])
			obs->tail[i][0] = 1;
	}
	memcpy (obs->ents, arena, sizeof arena);
	for (i = 0; i < NPROGS; i++)
		obs->globals[i] = globals[i].i;
	memcpy (obs->fp_msg, fp_msg, sizeof fp_msg);
	obs->file_from_pak = file_from_pak;
}

/* ---- recorders ---- */
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("CON %u %s", flags, text);
	state ("  after CON");
	if (fx.redirect_movevars) {
		/* The overflowing stopspeed was already sampled. Following fields
		 * must see both the new channel and the changed map settings. */
		fx.redirect_movevars = 0;
		movevars.stopspeed = -1;
		movevars.wateraccelerate = -0.0f;
		host_client = &svs.clients[(client_index (host_client) + 1) % MAX_CLIENTS];
		SZ_Init (&host_client->netchan.message, host_client->netchan.message_buf, MAX_MSGLEN);
	}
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

#define FATAL(fn, code) void fn (const char *fmt, ...) { \
	char text[512]; va_list args; \
	va_start (args, fmt); vsnprintf (text, sizeof text, fmt, args); va_end (args); \
	logf_ (#fn " %s\n", text); state ("  at " #fn); \
	if (obs) obs->fatal = code; \
	snapshot (); leave (code); }
FATAL (SV_Error, 3)
FATAL (Sys_Error, 4)

char *va (const char *format, ...)
{
	static char text[1024];
	va_list args;
	va_start (args, format);
	vsnprintf (text, sizeof text, format, args);
	va_end (args);
	logf_ ("va \"%s\"\n", text);
	return text;
}

/* ---- the tokenizer, as the engine's: argv, and the args after argv[0] ---- */
#define MAXARGS	80
static char token_buf[MSGMAX + MAXARGS];
static char args_buf[MSGMAX];
static const char *argv_[MAXARGS];
static int argc_;
static const char *args_ = "";

void Cmd_TokenizeString (const char *text)
{
	char *out = token_buf;
	logf_ ("Cmd_TokenizeString \"%s\"\n", text);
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

void Cvar_RegisterVariable (cvar_t *variable)
{
	logf_ ("Cvar_RegisterVariable %s\n", variable->name);
}

/* ---- info strings: \key\value pairs ---- */
const char *Info_ValueForKey (const char *s, const char *key)
{
	static char value[4][512];
	static int which;
	char k[512];
	char *v = value[which = (which + 1) & 3];
	logf_ ("Info_ValueForKey %s %s\n", s == svs.info ? "svs.info" : "userinfo", key);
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

void Info_SetValueForKey (char *s, const char *key, const char *value, size_t maxsize)
{
	char add[1024];
	logf_ ("Info_SetValueForKey %s \"%s\" %zu\n", key, value, maxsize);
	q_snprintf (add, sizeof add, "\\%s\\%s", key, value);
	if (strlen (s) + strlen (add) < maxsize)
		q_strlcat (s, add, maxsize);
	state ("  after Info_SetValueForKey");
}

void Info_Print (const char *s)
{
	logf_ ("Info_Print %s \"%s\"\n", s == svs.info ? "svs.info" : "userinfo", s);
}

/* ---- edicts and progs ---- */
edict_t *EDICT_NUM (int n)
{
	logf_ ("EDICT_NUM %d\n", n);
	if (n < 0 || n >= fx.max_edicts)
		SV_Error ("%s: bad number %i", "EDICT_NUM", n);
	return EDICT (n);
}

int NUM_FOR_EDICT (edict_t *e)
{
	int n = edict_index (e);
	logf_ ("NUM_FOR_EDICT %d\n", n);
	return n;
}

const char *PR_GetString (int num)
{
	logf_ ("PR_GetString %d\n", num);
	if (num < 0) {
		CHECK (-num - 1 < engine_count);
		return engine_strings[-num - 1];
	}
	return num < NSTRINGS ? strings[num] : "?bad";
}

int PR_SetEngineString (const char *s)
{
	logf_ ("PR_SetEngineString \"%s\"\n", s);
	CHECK (engine_count < 64);
	engine_strings[engine_count++] = s;
	return -engine_count;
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

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	int i;
	logf_ ("PR_ExecuteProgram %d %s self %d time %a parms %016llx\n", fnum, funcname,
	       *sv_globals.self, *sv_globals.time, fnv (sv_globals.parm, NUM_SPAWN_PARMS * 4, 3));
	state ("  in PR_ExecuteProgram");
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		sv_globals.parm[i] += 1.0f;
	/* QuakeC can run anything: the C re-reads host_client and sv_player */
	if (fx.move_client && chance (50)) {
		host_client = &svs.clients[rnd () % MAX_CLIENTS];
		sv_player = EDICT (1 + rnd () % (NEDICTS - 1));
	}
}

eval_t *GetEdictFieldValue (edict_t *ed, const char *field)
{
	int which = !strcmp (field, "maxspeed");
	int none = which ? fx.no_maxspeed : fx.no_gravity;
	logf_ ("GetEdictFieldValue %s -> %d (%d)\n", field, none ? -1 : which, edict_index (ed));
	return none ? NULL : (eval_t *) (EXTRA (ed) + which);
}

/* ---- the rest of the server ---- */
static void logbuf (const sizebuf_t *b)
{
	int i = client_index ((const client_t *) ((const byte *) b - offsetof (client_t, netchan.message)));
	logf_ (" buf %d", i);
}

void SV_FullClientUpdate (client_t *client, sizebuf_t *buf)
{
	logf_ ("SV_FullClientUpdate %d", client_index (client));
	logbuf (buf);
	logf_ ("\n");
	if (client->state >= cs_connected)
		MSG_WriteByte (buf, 0x40 + client_index (client));
}

int SV_CalcPing (client_t *cl)
{
	int i = client_index (cl);
	logf_ ("SV_CalcPing %d\n", i);
	return i == 3 ? 999999 : i == 4 ? -5 : i * 37 + (int) (fx.seed % 50);
}

void SV_ExtractFromUserinfo (client_t *cl)
{
	logf_ ("SV_ExtractFromUserinfo %d\n", client_index (cl));
	state ("  in SV_ExtractFromUserinfo");
	cl->playerclass++;
}

void SV_BeginRedirect (redirect_t rd)	{ logf_ ("SV_BeginRedirect %d\n", (int) rd); }
void SV_EndRedirect (void)		{ logf_ ("SV_EndRedirect\n"); }

void SV_DropClient (client_t *drop)
{
	logf_ ("SV_DropClient %d\n", client_index (drop));
	state ("  in SV_DropClient");
	if (fx.drop_zombie)
		drop->state = cs_zombie;
}

void SV_ReplayCommands (client_t *cl, const usercmd_t *oldest, const usercmd_t *oldcmd,
			const usercmd_t *newcmd)
{
	logf_ ("SV_ReplayCommands %d %016llx %016llx %016llx\n", client_index (cl),
	       fnv (oldest, sizeof *oldest, 1), fnv (oldcmd, sizeof *oldcmd, 1), fnv (newcmd, sizeof *newcmd, 1));
	state ("  in SV_ReplayCommands");
}

void SV_LinkEdict (edict_t *ent, qboolean touch_triggers)
{
	logf_ ("SV_LinkEdict %d %d %a %a %a\n", edict_index (ent), touch_triggers,
	       ent->v.origin[0], ent->v.origin[1], ent->v.origin[2]);
}

void SV_SendEffect (sizebuf_t *sb, int idx)
{
	logf_ ("SV_SendEffect %d", idx);
	logbuf (sb);
	logf_ ("\n");
	MSG_WriteByte (sb, idx);
	MSG_WriteByte (sb, sv.Effects[idx].type);
}

/* SZ_Init's, for a buffer with no storage: never here */
void *Hunk_AllocName (int size, const char *name) { (void) size; (void) name; abort (); }

const char *SV_GetLevelname (void)
{
	logf_ ("SV_GetLevelname\n");
	sizebuf_t *msg = &host_client->netchan.message;
	if (obs && fx.kind == UCMD && fx.seed % 7 == 0 && msg->maxsize == MAX_MSGLEN && msg->allowoverflow) {
		/* Leave room for the empty level name and gravity only. */
		msg->cursize = MAX_MSGLEN - 1 - 4;
		fx.redirect_movevars = 1;
	}
	return fx.seed % 7 ? "The Ruined Village" : "";
}

long FS_OpenFile (const char *filename, FILE **file, unsigned int *path_id)
{
	int i;
	CHECK (!path_id);
	logf_ ("FS_OpenFile \"%s\" NULL\n", filename);
	for (i = 0; i < NFILES; i++) {
		if (files[i].name && !strcmp (files[i].name, filename)) {
			*file = fmemopen (file_data[i], files[i].len ? files[i].len : 1, "rb");
			CHECK (*file);
			if (!files[i].len)
				fgetc (*file);	/* an empty file */
			file_from_pak = files[i].pak;
			return files[i].declared;
		}
	}
	*file = NULL;
	file_from_pak = 0;
	return -1;
}

/* ---- the case ---- */
static float odd_float (void)
{
	/* past the int range on purpose: x86 converts those to INT_MIN */
	static const float edge[] = {
		0, -0.0f, 1, -1, 0.5f, 102, 101.99f, 2.5f, 255.9f, 1e10f, -1e10f, 2147483648.0f,
		-2147483904.0f, 3e9f, -3e9f, 2147483520.0f, -2147483648.0f, 3.4e38f, 0.999f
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

static const char *pick_name (void)
{
	static char name[64];
	static const char *const names[] = {
		"player", "Paladin of the Pentacle", "", "a\"quote", "%s%n%d", "x"
	};
	if (chance (10)) {
		memset (name, 'n', 31);
		name[31] = 0;
		return name;
	}
	return names[rnd () % (sizeof names / sizeof names[0])];
}

static int arg_index (int count)
{
	static const int edge[] = { 0, 1, -1, -2, -3, -10, 2147483647, -2147483647 - 1 };
	switch (rnd () % 6) {
	case 0: return edge[rnd () % (sizeof edge / sizeof edge[0])];
	case 1: return count - 1 - (int) (rnd () % 3);
	default: return (int) (rnd () % (unsigned) (count + 2));
	}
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

/* a string command line, its arguments drawn for the command */
static void make_command (char *out, size_t size)
{
	static const char *const dl_names[] = {
		"skins/a.pcx", "models/b.mdl", "modelsx/b.mdl", "sound/c.wav", "maps/demo1.bsp",
		"MAPS/demo1.bsp", "Skins/A.PCX", "maps/pak.bsp", "../etc/passwd", "skins/../../x",
		".hidden/x", "/etc/passwd", "\\\\x\\\\y", "\\skins/a.pcx", "noslash", "c:/windows/x", "", "skins/",
		"modelsx/c.spr", "sound/missing.wav", "skins/empty.pcx", "skins/big.pcx", "skins/huge.pcx", "skins/short.pcx",
		"maps/x..bsp"
	};
	static const char *const keys[] = { "name", "team", "*spectator", "skin", "topcolor", "" };
	char *p = out;
	const char *end = out + size;
	const char *cmd = commands[rnd () % NCOMMANDS];
	int spawncount = chance (85) ? svs.spawncount : svs.spawncount + 1 + (int) (rnd () % 3);
	int i, n;
	if (chance (3))
		put (&p, end, " \t");
	put (&p, end, "%s", cmd);
	/* steer the signon commands to a client that can run them */
	if (chance (40) && (!strcmp (cmd, "modellist") || !strcmp (cmd, "soundlist") ||
			    !strcmp (cmd, "prespawn") || !strcmp (cmd, "spawn")))
		host_client->state = cs_connected;
	if (!strcmp (cmd, "modellist") || !strcmp (cmd, "soundlist")) {
		int max = cmd[0] == 'm' ? MAX_MODELS : MAX_SOUNDS;
		if (chance (30))
			host_client->protocol = PROTOCOL_VERSION_EXT - 1;
		put (&p, end, " %d", spawncount);
		if (chance (90))
			put (&p, end, " %d", chance (20) ? max - 2 - (int) (rnd () % 3) : arg_index (max));
		if (chance (5))
			put (&p, end, " %u", 4294967295u - rnd () % 3);
	} else if (!strcmp (cmd, "prespawn")) {
		put (&p, end, " %d", spawncount);
		if (chance (90)) {
			if (chance (8)) {
				paths |= 1u << P_PRESPAWN_NEG;
				/* far enough back to fault, on both sides alike */
				put (&p, end, " %d", chance (15) ? -100000000 : -1 - (int) (rnd () % 4));
			} else {
				put (&p, end, " %d", (int) (rnd () % (MAX_SIGNON_BUFFERS + 2)));
			}
		}
	} else if (!strcmp (cmd, "spawn") || !strcmp (cmd, "begin") || !strcmp (cmd, "new")) {
		if (chance (95))
			put (&p, end, " %d", spawncount);
	} else if (!strcmp (cmd, "say") || !strcmp (cmd, "say_team")) {
		switch (rnd () % 9) {
		case 0: break;
		case 1: put (&p, end, " \"hello there\""); break;
		case 2: put (&p, end, " `%d", (int) (rnd () % 260) - 2); break;
		case 3: put (&p, end, " \"`%d\"", (int) (rnd () % 260)); break;
		case 4:
			put (&p, end, " ");
			for (i = 0; i < 2100 && p < end - 2; i++)
				*p++ = 'a' + i % 26;
			*p = 0;
			break;
		case 5: put (&p, end, " \"unterminated"); break;
		case 6: put (&p, end, " `"); break;
		default: put (&p, end, " gg %s no re", pick_name ()); break;
		}
	} else if (!strcmp (cmd, "rate") || !strcmp (cmd, "msg") || !strcmp (cmd, "ptrack")) {
		static const int edge[] = { 0, 1, 499, 500, 501, 2500, 9999, 10000, 10001, -5, 32, 31, 33 };
		if (chance (80))
			put (&p, end, " %d", chance (50) ? edge[rnd () % (sizeof edge / sizeof edge[0])]
							  : (int) (rnd () % 40) - 4);
		if (chance (5))
			put (&p, end, " extra");
	} else if (!strcmp (cmd, "setinfo")) {
		n = (int) (rnd () % 4);
		for (i = 0; i < n; i++)
			put (&p, end, " %s", i == 0 ? (chance (80) ? keys[rnd () % 6] : "\"\"") :
			     chance (50) ? pick_name () : "\"blue team\"");
	} else if (!strcmp (cmd, "download")) {
		if (chance (5)) {
			/* longer than MAX_OSPATH: q_strlcpy truncates */
			put (&p, end, " skins/%.*s", (int) (end - p - 16), long_name);
		} else if (chance (95)) {
			put (&p, end, " %s", dl_names[rnd () % (sizeof dl_names / sizeof dl_names[0])]);
		}
	} else if (chance (5)) {
		put (&p, end, " junk 1 2");
	}
}

static void setup (void)
{
	int i, k;
	static char lightstyle[MAX_LIGHTSTYLES][16];
	static char userinfo_team[4][32];

	/* Every child forks from a parent that never runs this, so sv, svs,
	 * the edicts and the globals start zeroed; writing them all again would
	 * only copy pages. */
	engine_count = 0;
	paths = 0;

	/* the server */
	svs.spawncount = (int) (rnd () % 50);
	strcpy (svs.info, chance (70) ? "\\hostname\\test\\*gamedir\\portals" : "\\hostname\\test");
	sv.time = odd_double (500.0);
	realtime = chance (95) ? 1000.0 + (double) (rnd () % 100000) / 64.0 : odd_double (1000.0);
	sv.cd_track = (byte) rnd ();
	strcpy (sv.midi_name, chance (50) ? "casa1" : "");
	sv.num_edicts = (int) (rnd () % NEDICTS) + 1;
	fx.max_edicts = chance (70) ? NEDICTS : MAX_CLIENTS + (int) (rnd () % 20);
	for (i = 0; i < MAX_LIGHTSTYLES; i++) {
		snprintf (lightstyle[i], sizeof lightstyle[i], "%.*s", (int) (rnd () % 12), "mmnmmommommnonmmonqnmmo");
		sv.lightstyles[i] = chance (10) ? NULL : lightstyle[i];
	}
	/* the precaches: the spawn dummy at 0, names up to a NULL or full */
	sv.sound_precache[0] = sv.model_precache[0] = "";
	{
		int nm = chance (12) ? MAX_MODELS - 1 : (int) (rnd () % 300);
		int ns = chance (10) ? MAX_SOUNDS - 1 : (int) (rnd () % 300);
		if (ns > MAX_SOUNDS - 1)
			ns = MAX_SOUNDS - 1;
		if (nm == MAX_MODELS - 1)
			paths |= 1u << P_MODEL_FULL;
		if (ns == MAX_SOUNDS - 1)
			paths |= 1u << P_SOUND_FULL;
		for (i = 1; i <= nm; i++)
			sv.model_precache[i] = model_names[i % 10];
		for (i = 1; i <= ns; i++)
			sv.sound_precache[i] = sound_names[i % 6];
		/* sv.sound_overflow follows the sounds: a classic modellist walks
		 * that far when both precaches are full */
		sv.sound_overflow = false;
	}
	sv.num_signon_buffers = 1 + (int) (rnd () % MAX_SIGNON_BUFFERS);
	for (i = 0; i < MAX_SIGNON_BUFFERS; i++) {
		sv.signon_buffer_size[i] = chance (10) ? 0 : (int) (rnd () % MAX_DATAGRAM);
		for (k = 0; k < MAX_DATAGRAM; k++)
			sv.signon_buffers[i][k] = (byte) (i * 31 + k);
	}
	for (i = 0; i < MAX_EFFECTS; i++)
		sv.Effects[i].type = chance (30) ? (int) (rnd () % 20) : 0;
	sv.edicts = EDICT (0);

	/* the progs */
	progs = &progs_header;
	/* short of the whole entvars, spawn's memset leaves the tail (siege_team) */
	progs_header.entityfields = chance (70) ? (int) (sizeof (entvars_t) / 4) : (int) (rnd () % (sizeof (entvars_t) / 4));
	sv_globals.total_secrets = &globals[1].f;
	sv_globals.total_monsters = &globals[2].f;
	sv_globals.found_secrets = &globals[3].f;
	sv_globals.killed_monsters = &globals[4].f;
	sv_globals.time = &globals[5].f;
	sv_globals.self = &globals[6].i;
	sv_globals.ClientConnect = &globals[7].i;
	sv_globals.PutClientInServer = &globals[8].i;
	sv_globals.ClientKill = &globals[9].i;
	sv_globals.parm = &globals[20].f;
	sv_globals.defLosses = chance (70) ? &globals[40].f : NULL;
	for (i = 1; i <= 4; i++)
		globals[i].f = chance (60) ? (float) (rnd () % 100) : odd_float ();
	globals[7].i = 11;
	globals[8].i = 12;
	globals[9].i = 13;
	SpectatorConnect = chance (70) ? 14 : 0;

	/* the cvars and flood protection */
	dmMode.integer = (int) (rnd () % 4);
	sv_maxspeed.value = chance (80) ? 360.0f : odd_float ();
	allow_download.integer = chance (85);
	allow_download_skins.integer = chance (80);
	allow_download_models.integer = chance (65);
	allow_download_sounds.integer = chance (80);
	allow_download_maps.integer = chance (70);
	sv_spectalk.integer = chance (60);
	sv_allowtaunts.integer = chance (70);
	fp_messages = chance (30) ? 0 : 1 + (int) (rnd () % 10);
	fp_persecond = 1 + (int) (rnd () % 6);
	fp_secondsdead = 1 + (int) (rnd () % 20);
	strcpy (fp_msg, chance (50) ? "" : "custom: slow down");
	file_from_pak = 0;
	for (i = 0; i < 3; i++)
		snprintf (userinfo_team[i], sizeof userinfo_team[i], "\\team\\%s", i == 0 ? "red" : i == 1 ? "blue" : "");
	movevars.gravity = 800;
	movevars.stopspeed = 100;
	movevars.maxspeed = odd_float ();
	movevars.spectatormaxspeed = 500;
	movevars.accelerate = 10;
	movevars.airaccelerate = 0.7f;
	movevars.wateraccelerate = 10;
	movevars.friction = 4;
	movevars.waterfriction = 1;
	movevars.entgravity = odd_float ();

	/* the edicts */
	for (i = 0; i < NEDICTS; i++) {
		edict_t *e = EDICT (i);
		/* rare, so the spectator search runs into max_edicts too */
		e->v.classname = chance (3) ? 1 : chance (10) ? 0 : 2 + (int) (rnd () % (NSTRINGS - 2));
		e->v.health = chance (50) ? (float) ((int) (rnd () % 200) - 50) : odd_float ();
		e->v.deadflag = chance (60) ? 0 : odd_float ();
		e->v.skin = chance (30) ? 102 : chance (30) ? (float) (rnd () % 4) : odd_float ();
		e->v.siege_team = (float) (rnd () % 3);
		e->v.team = odd_float ();
		e->v.inventory = (float) (rnd () % 30);
		for (k = 0; k < 3; k++) {
			e->v.origin[k] = (float) ((int) (rnd () % 4000) - 2000);
			e->v.view_ofs[k] = odd_float ();
		}
		EXTRA (e)[0] = odd_float ();
		EXTRA (e)[1] = odd_float ();
	}

	/* the clients */
	for (i = 0; i < MAX_CLIENTS; i++) {
		client_t *c = &svs.clients[i];
		unsigned s = rnd () % 10;
		c->state = s < 2 ? cs_free : s < 3 ? cs_zombie : s < 5 ? cs_connected : cs_spawned;
		c->protocol = chance (50) ? PROTOCOL_VERSION_EXT : chance (80) ? PROTOCOL_VERSION_EXT - 1 : 100;
		c->spectator = chance (20);
		c->portals = chance (50);
		c->sendinfo = chance (20);
		c->siege_team = (int) (rnd () % 3);
		c->next_playerclass = (int) (rnd () % 7);
		c->playerclass = (int) (rnd () % 7);
		c->messagelevel = (int) (rnd () % 4);
		q_strlcpy (c->name, pick_name (), sizeof c->name);
		if (chance (80))
			q_strlcpy (c->userinfo, userinfo_team[rnd () % 3], sizeof c->userinfo);
		q_strlcat (c->userinfo, "\\name\\", sizeof c->userinfo);
		q_strlcat (c->userinfo, c->name, sizeof c->userinfo);
		c->edict = EDICT (i + 1);
		c->spawn_parms[3] = odd_float ();
		for (k = 0; k < MAX_CL_STATS; k++)
			c->stats[k] = (int) rnd ();
		c->spec_track = (int) (rnd () % 5);
		c->whensaidhead = (int) (rnd () % 10);
		for (k = 0; k < 10; k++)
			c->whensaid[k] = chance (30) ? 0 : chance (70) ? realtime - (double) (rnd () % 1000) / 100.0
								: odd_double (realtime);
		c->lockedtill = chance (70) ? 0 : chance (50) ? realtime + (double) (rnd () % 3000) / 100.0
								: odd_double (realtime);
		if (fx.float_mode == 0 && chance (5)) {
			c->lockedtill = NAN;
			paths |= 1u << P_NAN;
		}
		c->netchan.rate = chance (70) ? 1.0 / 2500 : chance (50) ? 0.0 : (double) odd_float ();
		if (chance (5))
			c->netchan.rate = 1.0 / 3e9;
		c->netchan.incoming_sequence = (int) (rnd () % 1000);
		c->netchan.incoming_acknowledged = c->netchan.incoming_sequence - (int) (rnd () % 3);
		c->netchan.outgoing_sequence = c->netchan.incoming_sequence + (int) (rnd () % 5) - 2;
		c->netchan.frame_latency = 0.25f;
		c->netchan.frame_rate = 0.5f;
		c->netchan.drop_count = 3;
		c->netchan.good_count = 9;
		c->delta_sequence = 7;
		c->send_message = true;
		/* the engine's message is MAX_MSGLEN and may overflow; a short one
		 * overflows here, and a few refuse to (fatal, Sys_Error) */
		SZ_Init (&c->netchan.message, c->netchan.message_buf,
			 chance (70) ? MAX_MSGLEN : 16 + (int) (rnd () % 900));
		c->netchan.message.allowoverflow = chance (97);
		c->netchan.message.cursize = chance (60) ? 0 : (int) (rnd () % (c->netchan.message.maxsize + 1));
		for (k = 0; k < c->netchan.message.cursize; k++)
			c->netchan.message_buf[k] = (byte) (k * 7 + i);
	}

	/* the download files */
	memset (files, 0, sizeof files);
	{
		static const char *const names[] = {
			"skins/a.pcx", "models/b.mdl", "sound/c.wav", "maps/demo1.bsp", "maps/pak.bsp",
			"skins/empty.pcx", "skins/big.pcx", "skins/short.pcx"
		};
		for (i = 0; i < NFILES; i++) {
			files[i].name = names[i];
			files[i].len = i == 5 ? 0 : i == 6 ? 4000 : (int) (rnd () % 3000);
			files[i].declared = files[i].len;
			files[i].pak = i == 4 || chance (20);
			for (k = 0; k < files[i].len; k++)
				file_data[i][k] = (byte) (k * 13 + i);
		}
		/* the size FS_OpenFile reports past the bytes there are: the
		 * download never finishes (premature EOF), and a declared size
		 * past INT_MAX truncates */
		files[7].declared = files[7].len + 1 + (long) (rnd () % 3000);
		if (chance (5))
			files[1].declared = 4294967296L + files[1].len;
	}

	/* the client the command or packet is for */
	fx.host = (int) (rnd () % MAX_CLIENTS);
	host_client = &svs.clients[fx.host];
	sv_player = chance (90) ? host_client->edict : EDICT (rnd () % NEDICTS);
	fx.move_client = chance (15);
	fx.no_gravity = chance (20);
	fx.no_maxspeed = chance (20);
	fx.drop_zombie = chance (70);
	/* host_client's own download, part sent */
	if (chance (30)) {
		int f = (int) (rnd () % NFILES);
		host_client->download = fmemopen (file_data[f], files[f].len ? files[f].len : 1, "rb");
		CHECK (host_client->download);
		host_client->downloadsize = files[f].len + (chance (20) ? (int) (rnd () % 2000) : 0);
		host_client->downloadcount = chance (50) ? 0 : (int) (rnd () % (files[f].len + 1));
		if (host_client->downloadcount)
			fseek (host_client->download, host_client->downloadcount, SEEK_SET);
		if (!files[f].len)
			fgetc (host_client->download);
	}
	/* a client spawned and connected the right way */
	if (chance (40)) {
		host_client->state = chance (50) ? cs_connected : cs_spawned;
		host_client->spectator = chance (20);
	}
}

/* a packet: clc ops with their payloads, sometimes cut short */
static void make_message (void)
{
	byte *p = fx.msg;
	byte *end = fx.msg + sizeof fx.msg - 600;
	int ops = 1 + (int) (rnd () % 6), i, k;
	for (i = 0; i < ops && p < end; i++) {
		switch (rnd () % 12) {
		case 0: *p++ = clc_nop; break;
		case 1: *p++ = clc_delta; *p++ = (byte) rnd (); break;
		case 2: case 3:
			*p++ = clc_move;
			for (k = 0; k < 3; k++) {
				byte bits = (byte) rnd ();
				int n = 1 + (k == 2) + 2 * (1 + !!(bits & 1) + !!(bits & 0x80)) +
					!!(bits & 2) + !!(bits & 4) + !!(bits & 8) + !!(bits & 16) +
					!!(bits & 32) + !!(bits & 64);
				*p++ = bits;
				while (--n > 0)
					*p++ = (byte) rnd ();
			}
			break;
		case 4: case 5: case 6: {
			char line[MSGMAX];
			size_t n;
			make_command (line, 512);
			n = strlen (line);
			*p++ = clc_stringcmd;
			memcpy (p, line, n);
			p += n;
			if (chance (97))
				*p++ = 0;
			break;
		}
		case 7: {
			*p++ = clc_tmove;
			for (k = 0; k < 6; k++)
				*p++ = (byte) rnd ();
			break;
		}
		case 8: *p++ = clc_inv_select; *p++ = (byte) rnd (); break;
		case 9: {
			static const byte edge[] = { 0, 1, 255, 254, 128 };
			*p++ = clc_get_effect;
			*p++ = chance (40) ? edge[rnd () % 5] : (byte) (rnd () % MAX_EFFECTS);
			break;
		}
		case 10: {
			static const byte bad[] = { clc_bad, 2, 9, 200, 255 };
			*p++ = bad[rnd () % 5];
			break;
		}
		default: *p++ = clc_nop; break;
		}
	}
	fx.msglen = (int) (p - fx.msg);
	/* cut short: the reader runs out (badread) */
	if (chance (15) && fx.msglen > 1)
		fx.msglen -= 1 + (int) (rnd () % (unsigned) (fx.msglen - 1));
}

static void make_fixture (enum kind kind, unsigned seed)
{
	memset (&fx, 0, offsetof (struct fixture, text));
	fx.kind = kind;
	fx.seed = seed;
	fx.float_mode = (int) (seed % 3);
	fx.msglen = 0;
	rng_state = seed * 2654435761u + 0x9e3779b9u + kind * 77u;
	if (!rng_state)
		rng_state = 1;
}

#ifdef VM_CALLBACKS
extern int SV_TryExecuteClientMessage (client_t *cl);
extern int SV_TryExecuteUserCommand (const char *text);
#endif

static void invoke (enum side side)
{
	int k;
	switch (fx.kind) {
	case UCMD:
		make_command (fx.text, rnd () % 4 ? 300 : sizeof fx.text);
#ifdef VM_CALLBACKS
		CHECK (SV_TryExecuteUserCommand (fx.text) == 0);
#else
		CALL (SV_ExecuteUserCommand, fx.text);
#endif
		break;
	case CLIENTMSG:
		make_message ();
		memcpy (net_buf, fx.msg, fx.msglen);
		SZ_Init (&net_message, net_buf, sizeof net_buf);
		net_message.cursize = fx.msglen;
		MSG_BeginReading ();
		fx.cl = chance (80) ? fx.host : (int) (rnd () % MAX_CLIENTS);
		/* only this client's frames are read: 64 pages, not 2048 */
		for (k = 0; k < UPDATE_BACKUP; k++) {
			client_frame_t *frame = &svs.clients[fx.cl].frames[k];
			frame->senttime = chance (90) ? realtime - (double) (rnd () % 1000) / 100.0
						     : odd_double (realtime);
			frame->ping_time = (float) (rnd () % 100);
		}
#ifdef VM_CALLBACKS
		CHECK (SV_TryExecuteClientMessage (&svs.clients[fx.cl]) == 0);
#else
		CALL (SV_ExecuteClientMessage, &svs.clients[fx.cl]);
#endif
		break;
	default:
		CALL (SV_UserInit);
		break;
	}
}

/* the child's final paths, from the state it leaves */
static void final_paths (void)
{
	int i;
	if (!obs)
		return;
	for (i = 0; i < MAX_CLIENTS; i++) {
		if (svs.clients[i].netchan.message.overflowed)
			paths |= 1u << P_OVERFLOW;
	}
	/* a sound name in a model list: the classic walk went past the models */
	if (!strncmp (fx.text, "modellist", 9) &&
	    memmem (host_client->netchan.message_buf, host_client->netchan.message.cursize,
		    "weapons/vorpswng.wav", 20))
		paths |= 1u << P_MODEL_PAST;
	/* #1161: a negative prespawn index is index 0, so the next request
	 * is never index 0 again (the bug answered "-1" with "... 0"). */
	if (fx.kind == UCMD && (paths & (1u << P_PRESPAWN_NEG))) {
		const byte *m = host_client->netchan.message_buf;
		int len = host_client->netchan.message.cursize, i;
		for (i = 0; i + 13 <= len; i++) {
			const byte *q;
			if (memcmp (m + i, "cmd prespawn ", 13))
				continue;
			q = memchr (m + i, '\n', (size_t) (len - i));
			if (q && q - (m + i) >= 2 && q[-1] == '0' && q[-2] == ' ')
				obs->violation |= 1;
		}
	}
	/* #1161: the policy applies to the name whatever its case, and
	 * "models/" means the directory, not any "models" prefix. */
	if (fx.kind == UCMD && !strncmp (fx.text, "download ", 9)) {
		static const struct { const char *dir; cvar_t *allow; } policy[] = {
			{ "skins/", &allow_download_skins }, { "models/", &allow_download_models },
			{ "sound/", &allow_download_sounds }, { "maps/", &allow_download_maps },
		};
		size_t k;
		for (k = 0; k < sizeof policy / sizeof policy[0]; k++)
			if (!strncasecmp (fx.text + 9, policy[k].dir, strlen (policy[k].dir)) &&
			    !policy[k].allow->integer &&
			    memmem (obs->log, obs->loglen, "FS_OpenFile", 11))
				obs->violation |= 2;
		if (!strncmp (fx.text + 9, "modelsx/", 8) && !allow_download_models.integer &&
		    allow_download.integer && !memmem (obs->log, obs->loglen, "FS_OpenFile", 11))
			obs->violation |= 4;
	}
	if (strstr (fx.text, "nextdl") || strstr (fx.text, "download")) {
		if (!host_client->download && strstr (obs->log, "Downloading"))
			paths |= 1u << P_NEXT_DONE;
		if (host_client->download && host_client->downloadcount < host_client->downloadsize &&
		    feof (host_client->download))
			paths |= 1u << P_DL_TRUNC;
	}
}

enum { BY_SIGNAL = 1000 };
static int run_child (enum side side, struct observation *o)
{
	pid_t pid;
	int status;
	memset (o, 0, offsetof (struct observation, log) + 1);
	memset (o->senttime, 0, sizeof o->senttime);
	memset (o->ping, 0, sizeof o->ping);
	pid = fork ();
	CHECK (pid >= 0);
	if (!pid) {
		obs = o;
		setup ();
		sv_before = fnv (&sv, sizeof sv, 7);
		invoke (side);
		final_paths ();
		snapshot ();
		leave (0);
	}
	CHECK (waitpid (pid, &status, 0) == pid);
	if (WIFSIGNALED (status))
		return BY_SIGNAL + WTERMSIG (status);
	CHECK (WIFEXITED (status));
	return WEXITSTATUS (status);
}

#ifdef GENERATOR
static void first_difference (const char *a, const char *b)
{
	size_t i = 0, line = 0;
	while (a[i] && a[i] == b[i]) {
		if (a[i] == '\n')
			line = i + 1;
		i++;
	}
	fprintf (stderr, "first log difference:\n  fast: %.300s\n  IEEE: %.300s\n", a + line, b + line);
}

/* everything a side leaves behind; NULL when the two agree byte for byte */
static const char *differs (const struct observation *c, const struct observation *r)
{
	int i;
	if (c->truncated || r->truncated) return "a truncated log";
	if (c->loglen != r->loglen || memcmp (c->log, r->log, c->loglen)) return "call log";
	if (c->fatal != r->fatal) return "fatal";
	if (c->input != r->input) return "input";
	if (memcmp (c->info, r->info, sizeof c->info) || c->spawncount != r->spawncount) return "svs";
	if (c->host != r->host) return "host_client";
	if (c->player != r->player) return "sv_player";
	if (c->readcount != r->readcount || c->badread != r->badread) return "read cursor";
	for (i = 0; i < MAX_CLIENTS; i++) {
		if (memcmp (c->head[i], r->head[i], CL_HEAD)) return "client head";
		if (memcmp (c->senttime[i], r->senttime[i], sizeof c->senttime[i])) return "frame senttime";
		if (memcmp (c->ping[i], r->ping[i], sizeof c->ping[i])) return "frame ping_time";
		if (memcmp (c->tail[i], r->tail[i], sizeof c->tail[i])) return "client tail";
		if (c->download_pos[i] != r->download_pos[i]) return "download position";
	}
	if (memcmp (c->ents, r->ents, sizeof c->ents)) return "edicts";
	if (memcmp (c->globals, r->globals, sizeof c->globals)) return "progs globals";
	if (memcmp (c->fp_msg, r->fp_msg, sizeof c->fp_msg)) return "fp_msg";
	if (c->file_from_pak != r->file_from_pak) return "file_from_pak";
	return NULL;
}

static int fastmath = 1;
static unsigned long long fast_cases[3], fast_differ[3];	/* by float_mode */
static unsigned long long fast_nan_cases, fast_nan_differ;	/* drew a NaN */
#endif

static unsigned long long digest;
static char record (enum kind kind, unsigned seed)
{
	struct observation *c = shared;
	int cs, o;
	make_fixture (kind, seed);
	phase = kind_name[kind];
	cs = run_child (PRIMARY, c);
	CHECK (cs == 0 || cs == 3 || cs == 4 || cs >= BY_SIGNAL);
	digest = fnv (&kind, sizeof kind, digest);
	digest = fnv (&cs, sizeof cs, digest);
	if (cs < BY_SIGNAL) {
		CHECK (!c->truncated && cs == c->fatal);
		if (c->violation) {
			phase = "#1161 prespawn index / download policy";
			CHECK (!c->violation);
		}
		digest = fnv (c->log, c->loglen, digest);
		digest = fnv (&c->input, sizeof *c - offsetof (struct observation, input), digest);
	}
#ifdef GENERATOR
	if (fastmath) {
		struct observation *f = shared + 1;
		/* The original fast-math allowance used completed cases only:
		 * a fatal child never reported its path bits. */
		int fs, nan = !cs && (c->paths & (1u << P_NAN));
		make_fixture (kind, seed);
		fs = run_child (FAST_SIDE, f);
		fast_cases[fx.float_mode]++;
		fast_nan_cases += !!nan;
		if (fs != cs || (fs < BY_SIGNAL && differs (f, c))) {
			fast_differ[fx.float_mode]++;
			fast_nan_differ += !!nan;
			if (getenv ("HARNESS_SHOW_FAST")) {
				const char *w = fs != cs ? "exit status" : differs (f, c);
				fprintf (stderr, "fast %s %u: %s\n", kind_name[kind], seed, w);
				if (!strcmp (w, "call log"))
					first_difference (f->log, c->log);
			}
			phase = "-ffast-math C on a fixture without NaN";
			CHECK (nan);
		}
	}
#endif
	comparisons++;
	kind_count[kind]++;
	if (cs >= BY_SIGNAL)
		signals++;
	else
		for (o = 0; o < NOUTCOMES; o++)
			if (memmem (c->log, c->loglen, outcome[o], strlen (outcome[o])))
				outcome_count[o]++;
	for (o = 0; o < P_COUNT; o++)
		if (cs < BY_SIGNAL && (c->paths & (1u << o)))
			path_count[o]++;
	if (cs) {
		fatals++;
		kind_fatal[kind]++;
	}
	return cs >= BY_SIGNAL ? '!' : '0' + cs;
}

/* Rust only: the departures.  A negative remaining download size (C: fread
 * overruns its stack buffer) and INT_MIN / -1 in the percentage (C: SIGFPE)
 * both abort the Rust. */
static void departure (int which)
{
	pid_t pid;
	int status;
	enum side side = PRIMARY;
	(void)side;
	phase = which ? "INT_MIN / -1 percentage (Rust aborts, C traps)" : "negative download remainder (Rust only)";
	{
		make_fixture (UCMD, 99 + which);
		pid = fork ();
		CHECK (pid >= 0);
		if (!pid) {
			obs = NULL;
			setup ();
			host_client->state = cs_spawned;
			host_client->download = fmemopen (file_data[0], 16, "rb");
			if (which) {
				/* count * 100 wraps to INT_MIN with nothing left to read */
				unsigned x = 0xa0000000u;
				CHECK (x * 100u == 0x80000000u);
				fseek (host_client->download, 0, SEEK_END);
				host_client->downloadsize = -1;
				host_client->downloadcount = (int) x;
				CHECK (host_client->downloadcount <= -1);
			} else {
				host_client->downloadsize = -5;
				host_client->downloadcount = 0;
			}
			CALL (SV_ExecuteUserCommand, "nextdl");
			leave (0);
		}
		CHECK (waitpid (pid, &status, 0) == pid);
		CHECK (WIFSIGNALED (status));
#ifdef GENERATOR
		CHECK (WTERMSIG (status) == SIGFPE);
#else
		CHECK (WTERMSIG (status) == SIGABRT);
#endif
	}
}

/* The live server's packet mix, for the CPU budget: no recording. */
static double bench (enum side side)
{
	static const char *const lines[] = {
		"pings", "say \"hello everybody\"", "modellist 3 0", "soundlist 3 0", "new", "msg 2",
		"rate 4000", "serverinfo", "ptrack 2", "setinfo topcolor 3", "say_team gg", "nextdl",
		"prespawn 3 0", "bogus"
	};
	clock_t start;
	int i, j, n;
	byte packet[1024];
	make_fixture (CLIENTMSG, 5);
	logging = 0;
	setup ();
	svs.spawncount = 3;
	for (i = 0; i < MAX_CLIENTS; i++) {
		svs.clients[i].state = cs_spawned;
		svs.clients[i].netchan.message.allowoverflow = true;
		SZ_Init (&svs.clients[i].netchan.message, svs.clients[i].netchan.message_buf, MAX_MSGLEN);
		svs.clients[i].netchan.message.allowoverflow = true;
		svs.clients[i].lockedtill = 0;
	}
	fp_messages = 0;
	fx.move_client = 0;
	n = 0;
	for (j = 0; j < (int) (sizeof lines / sizeof lines[0]); j++) {
		packet[n++] = clc_stringcmd;
		strcpy ((char *) packet + n, lines[j]);
		n += (int) strlen (lines[j]) + 1;
	}
	packet[n++] = clc_nop;
	packet[n++] = clc_delta;
	packet[n++] = 3;
	start = clock ();
	for (i = 0; i < 40000; i++) {
		client_t *cl = &svs.clients[i % MAX_CLIENTS];
		engine_count = 0;
		cl->state = cs_connected;
		cl->protocol = PROTOCOL_VERSION_EXT;
		SZ_Clear (&cl->netchan.message);
		memcpy (net_buf, packet, n);
		SZ_Init (&net_message, net_buf, sizeof net_buf);
		net_message.cursize = n;
		MSG_BeginReading ();
		CALL (SV_ExecuteClientMessage, cl);
		host_client = cl;
		CALL (SV_ExecuteUserCommand, "say_team the quick brown fox");
		CALL (SV_ExecuteUserCommand, "spawn 3");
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
	if (fault_at ("SV_DropClient", obs ? obs->loglen : 0))
		return 1;
	SV_DropClient (cl);
	return 0;
}

int SV_TryReplayCommands (client_t *cl, const usercmd_t *a, const usercmd_t *b, const usercmd_t *c)
{
	SV_ReplayCommands (cl, a, b, c);
	return fault_at ("SV_ReplayCommands", obs ? obs->loglen : 0);
}

int SV_TrySendEffect (sizebuf_t *sb, int idx)
{
	if (sv.Effects[idx].type == -1) {
		CHECK (sb == &host_client->netchan.message && idx == 17);
		return fault_at ("SV_SendEffect: bad type", obs->loglen);
	}
	SV_SendEffect (sb, idx);
	return 0;
}

static void check_routes (void)
{
	static const struct { const char *command, *fault; } cases[] = {
		{ "begin 7", "ClientConnect" }, { "begin 7", "PutClientInServer" },
		{ "begin 7", "SpectatorConnect" }, { "kill", "ClientKill" },
		{ "drop", "SV_DropClient" }, { NULL, "SV_ReplayCommands" },
		{ NULL, "SV_DropClient" }, { NULL, "SV_DropClient" },
		{ NULL, "SV_SendEffect: bad type" },
	};
	make_fixture (CLIENTMSG, 2);
	setup ();
	client_t *cl = host_client;
	fx.move_client = 0;
	svs.spawncount = 7;
	SpectatorConnect = 14;
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		obs->loglen = 0;
		cl->state = i < 3 ? cs_connected : cs_spawned;
		cl->spectator = i == 2;
		cl->edict->v.health = 100;
		cl->netchan.frame_latency = 0.25f;
		SZ_Init (&net_message, net_buf, sizeof net_buf);
		if (cases[i].command) {
			MSG_WriteByte (&net_message, clc_stringcmd);
			MSG_WriteString (&net_message, cases[i].command);
		} else if (i == 5) {
			MSG_WriteByte (&net_message, clc_move);
			/* Three commands with only the mandatory yaw, plus light level. */
			for (int j = 0; j < 10; j++)
				MSG_WriteByte (&net_message, 0);
		} else if (i == 8) {
			sv.Effects[17].type = -1;
			MSG_WriteByte (&net_message, clc_get_effect);
			MSG_WriteByte (&net_message, 17);
		} else {
			MSG_WriteByte (&net_message, i == 6 ? 255 : clc_nop);
		}
		int stop = net_message.cursize;
		MSG_WriteByte (&net_message, clc_delta);
		MSG_WriteByte (&net_message, 42);
		MSG_BeginReading ();
		if (i == 7) { /* malformed packet before the first opcode */
			msg_badread = true;
			stop = 0;
		}
		fault_target = cases[i].fault;
		int status = SV_TryExecuteClientMessage (cl);
		CHECK (msg_readcount == stop && cl->delta_sequence == -1 && !!msg_badread == (i == 7));
		CHECK (cl->netchan.frame_latency == 0.25f);
		if (i == 1)
			CHECK (strstr (obs->log, "ClientConnect") != NULL);
		check_cancelled (status, obs->loglen);
	}
}

static void check_failures (void)
{
	/* Like the seeded cases, start from the parent's zeroed storage. */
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

#ifndef GENERATOR
/* Additional observations for the independent Rust wire/rate model. */
static void properties (void)
{
	make_fixture (CLIENTMSG, 2);
	setup ();
	for (int i = 0; i < 256; i++) {
		char cmd[64];
		client_t *cl = host_client;
		snprintf (cmd, sizeof cmd, "rate %d", 50 * i - 500);
		SZ_Init (&net_message, net_buf, sizeof net_buf);
		MSG_WriteByte (&net_message, clc_stringcmd);
		MSG_WriteString (&net_message, cmd);
		MSG_WriteByte (&net_message, clc_delta);
		MSG_WriteByte (&net_message, i);
		MSG_WriteByte (&net_message, clc_inv_select);
		MSG_WriteByte (&net_message, 255 - i);
		MSG_BeginReading ();
		SV_ExecuteClientMessage (cl);
		printf ("%.17g %d %g %d\n", cl->netchan.rate, cl->delta_sequence,
			cl->edict->v.inventory, net_message.cursize - msg_readcount);
	}
}
#endif

int main (int argc, char **argv)
{
	unsigned seed, cases = argc > 1 ? (unsigned) atoi (argv[1]) : 6000;
	int k;
	memset (long_name, 'L', sizeof long_name - 1);
#ifdef GENERATOR
	if (getenv ("HARNESS_FASTMATH") && !strcmp (getenv ("HARNESS_FASTMATH"), "0"))
		fastmath = 0;
#else
	phase = "facts layout";
	CHECK (ServerLayoutMatches ());
	if (argc > 1 && !strcmp (argv[1], "--properties")) {
		properties ();
		return 0;
	}
#endif
	if (argc > 1 && !strcmp (argv[1], "--bench")) {
		phase = "CPU budget";
		double elapsed = bench (PRIMARY);
		elapsed += bench (PRIMARY);
		printf ("%.9f\n", elapsed);
#ifdef GENERATOR
		double fast = bench (FAST_SIDE);
		fast += bench (FAST_SIDE);
		printf ("%.9f\n", fast);
#endif
		return 0;
	}
	shared = mmap (NULL, 2 * sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK (shared != MAP_FAILED);

#ifdef VM_CALLBACKS
	check_failures ();
#endif
#ifndef GENERATOR
	departure (0);
#endif
	departure (1);
	for (seed = 1; seed <= cases; seed++) {
		char status[NKINDS + 1] = "...";
		digest = seed;
		status[UCMD] = record (UCMD, seed);
		if (seed % 2)
			status[CLIENTMSG] = record (CLIENTMSG, seed);
		if (seed % 50 == 1)
			status[USERINIT] = record (USERINIT, seed);
		printf ("%s %016llx\n", status, digest);
		fflush (stdout);
	}

	fprintf (stderr, "sv_ucmd_hw (hwsv): %llu cases, %llu fatal, %llu signals\n",
		 comparisons, fatals, signals);
	for (k = 0; k < NKINDS; k++)
		fprintf (stderr, "  %-15s %7llu cases, %5llu fatal\n", kind_name[k], kind_count[k], kind_fatal[k]);
	for (k = 0; k < NOUTCOMES; k++)
		fprintf (stderr, "  reached \"%s\": %llu\n", outcome[k], outcome_count[k]);
	for (k = 0; k < P_COUNT; k++)
		fprintf (stderr, "  path %s: %llu\n", path_name[k], path_count[k]);
#ifdef GENERATOR
	if (fastmath)
		fprintf (stderr, "  -ffast-math C differs from IEEE C in %llu of %llu cases that drew a NaN; "
			"%llu of %llu NaN-mode, %llu of %llu finite, %llu of %llu infinity-without-NaN\n",
			fast_nan_differ, fast_nan_cases, fast_differ[0], fast_cases[0],
			fast_differ[1], fast_cases[1], fast_differ[2], fast_cases[2]);
#endif
	munmap (shared, 2 * sizeof *shared);

	phase = "floors";
	for (k = 0; k < NOUTCOMES; k++)
		CHECK (outcome_count[k] >= 1);
	for (k = 0; k < P_COUNT; k++)
		CHECK (path_count[k] >= 1);

	return 0;
}
