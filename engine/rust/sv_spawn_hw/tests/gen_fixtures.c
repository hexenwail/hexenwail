/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * The C-only audit (GENERATE) and the release Rust replay share a fixture
 * driver but never link the two implementations together.
 *
 * Every engine function they call is a recorder here.  It appends its name,
 * its arguments and a digest of the server state to a call log, then does
 * what the engine's does to the state read afterwards: the hunk is a real
 * bump arena, PR_LoadProgs installs the case's globals and edict size,
 * ED_LoadFromFile spawns the case's entities and precaches, Mod_LeafPVS
 * hands out the case's visibility rows, the cvar setters set the cvar.
 *
 * Each child captures the log, server and client state, progs globals,
 * cvars, PVS calls and bytes touched in the hunk, even on fatal exits.
 * Normalise addresses in those observations before recording a digest.
 */
#include "quakedef.h"
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "sv_init.c"	/* sv, svs, localinfo */
#ifdef VM_CALLBACKS
#include "vm_disposition.h"
int SV_TrySpawnServer (const char *server, const char *startspot);
int SV_TryModelIndex (const char *name, int *out);
int SV_TryFlushSignon (void);
int SvSpawnHw_TryCalcPHS (void);
int SvSpawnHw_TryCreateBaseline (void);
#endif

#ifdef GENERATE
/* c_ is the IEEE C original (c_ref.c), f_ the same compiled with the engine's
 * -O2 -ffast-math. Only NaN fixtures may differ. */
#define ORACLE(p) \
	int p##SV_ModelIndex (const char *name); \
	void p##SV_FlushSignon (void); \
	const char *p##SV_GetLevelname (void); \
	void p##SV_SaveSpawnparms (void); \
	void p##SV_SpawnServer (const char *server, const char *startspot); \
	void p##SV_CalcPHSDoor (void); \
	void p##SV_CreateBaselineDoor (void);
ORACLE (c_)
ORACLE (f_)
#define PRIMARY C_SIDE
#define CALL(f, ...) (side == C_SIDE ? c_##f : f_##f) (__VA_ARGS__)
#else
#define PRIMARY RUST_SIDE
#define CALL(f, ...) f (__VA_ARGS__)
#endif
enum side { C_SIDE, RUST_SIDE, FAST_SIDE };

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

void SvSpawnHw_CalcPHS (void);
void SvSpawnHw_CreateBaseline (void);
size_t SvSpawnHw_TargetFactsSize (void);
/* Native adapter doors for direct release calls. */
#define SV_CalcPHSDoor SvSpawnHw_CalcPHS
#define SV_CreateBaselineDoor SvSpawnHw_CreateBaseline
size_t SvSpawnHw_RustFactsSize (void);

/* ---- the engine's storage ---- */
char		localmodels[MAX_MODELS][8];
sv_globals_t	sv_globals;
int		pr_edict_size, host_hunklevel, host_string_count;
#ifndef ENGINE_STORAGE
int		sv_max_edicts;
#endif
double		host_frametime, realtime;
client_t	*host_client;
sizebuf_t	net_message;
#define CVAR(n, s)	cvar_t n = {#n, s, CVAR_NONE}
CVAR(coop, "0"); CVAR(deathmatch, "1"); CVAR(randomclass, "0"); CVAR(damageScale, "1");
CVAR(shyRespawn, "0"); CVAR(spartanPrint, "1"); CVAR(meleeDamScale, "0.66");
CVAR(manaScale, "1"); CVAR(tomeMode, "0"); CVAR(tomeRespawn, "0"); CVAR(w2Respawn, "0");
CVAR(altRespawn, "0"); CVAR(fixedLevel, "0"); CVAR(autoItems, "0"); CVAR(dmMode, "0");
CVAR(easyFourth, "0"); CVAR(patternRunner, "0"); CVAR(maxclients, "8"); CVAR(skill, "1");
CVAR(max_temp_edicts, "30");
static cvar_t *cvars[] = {
	&coop, &deathmatch, &randomclass, &damageScale, &shyRespawn, &spartanPrint, &meleeDamScale,
	&manaScale, &tomeMode, &tomeRespawn, &w2Respawn, &altRespawn, &fixedLevel, &autoItems,
	&dmMode, &easyFourth, &patternRunner, &maxclients, &skill, &max_temp_edicts
};
#define NCVARS	((int)(sizeof cvars / sizeof cvars[0]))

/* ---- fixture ---- */
enum { ARENA = 24 << 20, LOGMAX = 1 << 20, MAXLEAFS = 4200, NSUB = 32, NPROGS = 256, EDICT_EXTRA = 64 };
#define MAX_EDICT_SIZE	((int)sizeof (edict_t) + 4 * EDICT_EXTRA)

static _Alignas(64) byte arena[ARENA];
static size_t arena_low, arena_high;
static _Alignas(16) byte old_edicts[MAX_EDICTS * MAX_EDICT_SIZE];
static qmodel_t world, submodels[NSUB];
static mleaf_t leaves[MAXLEAFS + 2];
static byte *pvs_rows;		/* (numleafs+1) rows of `used + 8` bytes */
static size_t pvs_stride;
static byte novis[(MAX_MAP_LEAFS + 7) / 8];
static union { float f; int i; } progs_old[NPROGS], progs_new[NPROGS];
static const char *engine_strings[64];
static int engine_count;
static char world_name[MAX_QPATH];
static char entity_text[64];

enum kind { SPAWN, MODELINDEX, FLUSH, LEVELNAME, SAVEPARMS, CALCPHS, BASELINE, NKINDS };
enum baseline_case { RANDOM_ENTS, PACKETS, NO_PALADIN, NO_MODEL, NO_BUFFER };
static const char *const kind_name[NKINDS] = {
	"spawn", "modelindex", "flush", "levelname", "saveparms", "calcphs", "baseline"
};

/* everything a case decides, from its seed */
struct fixture {
	enum kind kind;
	enum baseline_case baseline;
	unsigned seed;
	int numleafs, shape, density, numsubmodels, missing_world, strings_ok;
	int edict_size, num_edicts, temp_edicts, max_edicts, hunklevel;
	int no_spartan, no_maxplayers, null_startspot, move_client;
	int precache_count, full_precache, paladin_last, unprecached;
	int prefill, start_signon, initial_state;
	int float_mode;			/* 0 any, 1 finite only, 2 no NaN */
	int dirty_hunk;			/* allocations not zeroed: PVS padding */
	char server[96], startspot[96];
	const char *probe;		/* MODELINDEX's name */
	float message;			/* LEVELNAME's world v.message */
	int netname, string_count;
};
static struct fixture fx;

static const char *const names[] = {
	"", "models/paladin.mdl", "models/a.mdl", "models/b.mdl", "models/torch.mdl",
	"models/never.mdl", "*1", "*2", "maps/demo1.bsp", "Models/paladin.mdl",
	"models/paladin.md", "models/paladin.mdlx", "progs/x.mdl", "models/c.mdl"
};
#define NNAMES	((int)(sizeof names / sizeof names[0]))
static const char *const hwstrings[] = { "The Ruined Village", "Blackmarsh", "", "Thysis" };
static const char filler[] = "models/filler.mdl";

/* ---- observation ---- */
struct observation {
	int fatal, truncated;
	size_t loglen;
	char log[LOGMAX];
	server_t sv;
	unsigned long long svs_hash;
	sv_globals_t globals;
	int progs_old[NPROGS], progs_new[NPROGS];
	struct { float value; int integer; char string[16]; } cvar[NCVARS];	/* by text: literals need not merge */
	ptrdiff_t host_client;
	double realtime, frametime;
	int pr_edict_size;
	unsigned long long pvs_calls, pvs_hash;
	size_t arena_used;
	byte arena[ARENA];
};
static struct observation *obs, *shared;
static const char *phase;
static unsigned long long comparisons, children, spawns, fatals, aborts_checked;
static unsigned long long kind_count[NKINDS], kind_fatal[NKINDS];
/* the fatal spawn outcomes the generator must reach */
static const char *const outcome[] = {
	"no HexenWorld string table", "not found", "invalid visible leaf count",
	"model models/paladin.mdl not precached", "MAX_SIGNON_BUFFERS-1", "EDICT_NUM: bad number",
	"not precached"
};
#define NOUTCOMES	((int)(sizeof outcome / sizeof outcome[0]))
static unsigned long long outcome_count[NOUTCOMES];

#define CHECK(c) do { if (!(c)) { \
	fprintf (stderr, "%s:%d: %s (seed %u): %s\n", __FILE__, __LINE__, phase, fx.seed, #c); \
	exit (1); } } while (0)

static void logf_ (const char *fmt, ...) FUNC_PRINTF(1,2);
static void logf_ (const char *fmt, ...)
{
	va_list args;
	int n;
	if (!obs)
		return;
	va_start (args, fmt);
	n = vsnprintf (obs->log + obs->loglen, LOGMAX - obs->loglen, fmt, args);
	va_end (args);
	if (n < 0 || (size_t) n >= LOGMAX - obs->loglen)
		obs->truncated = 1;
	else
		obs->loglen += n;
}

/* Normalise only pointer fields, never arbitrary words in buffers or edicts.
 * Carry the region and offset, including old vs newly allocated edicts and
 * the VM name pointer vs the server copy of the map name. */
static uintptr_t pointer_id (const void *p)
{
	if (!p) return 0;
#define REGION(id, obj) do { \
	uintptr_t offset = (uintptr_t)p - (uintptr_t)&(obj); \
	if (offset < sizeof (obj)) return ((uintptr_t)(id) << 25) + offset; \
} while (0)
	REGION (1, sv);
	REGION (2, arena);
	REGION (3, old_edicts);
	REGION (4, world);
	REGION (5, submodels);
	REGION (6, localmodels);
	REGION (7, world_name);
	REGION (8, progs_new);
	REGION (9, progs_old);
	REGION (10, filler);
#undef REGION
	for (int i = 0; i < NNAMES; ++i)
		if (p == names[i]) return 100 + i;
	for (int i = 0; i < 4; ++i)
		if (p == hwstrings[i]) return 200 + i;
	CHECK (!"unrecognised pointer");
}

static void normalise (server_t *s)
{
	static const char zero[8];
	if (s->model_precache[0] && s->model_precache[0] == s->sound_precache[0]) {
		CHECK (!memcmp (s->model_precache[0], zero, 8));
		s->model_precache[0] = s->sound_precache[0] = (const char *) 1;
	} else {
		s->model_precache[0] = (const char *) pointer_id (s->model_precache[0]);
	}
#define NORMALISE(field) s->field = (__typeof__(s->field)) pointer_id (s->field)
	NORMALISE (worldmodel);
	NORMALISE (edicts);
	NORMALISE (pvs);
	NORMALISE (phs);
	NORMALISE (datagram.data);
	NORMALISE (reliable_datagram.data);
	NORMALISE (multicast.data);
	NORMALISE (master.data);
	NORMALISE (signon.data);
	for (int i = 1; i < MAX_MODELS; i++) {
		NORMALISE (models[i]);
		NORMALISE (model_precache[i]);
	}
#undef NORMALISE
}

/* A 64-bit word hash: sv is 115 KB and is hashed at every recorded call. */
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

/* A recorder's view of the server: the fields the two sides could order
 * differently, and a hash of all of sv. */
static void state (const char *what)
{
	static server_t copy;
	if (!obs)
		return;
	copy = sv;
	normalise (&copy);
	logf_ ("%s | state %d edicts %d time %a rt %a ft %a signon %d/%d n%d hash %016llx\n",
	       what, sv.state, sv.num_edicts, sv.time, realtime, host_frametime,
	       sv.signon.cursize, sv.signon.maxsize, sv.num_signon_buffers,
	       fnv (&copy, sizeof copy, 0xcbf29ce484222325ULL));
}

/* Preserve the full svs comparison without copying 10 MiB through the
 * shared mapping per child. In this driver every frame-history byte starts
 * zero and must stay zero. Digest the rest with stable edict identities. */
static unsigned long long static_hash (void)
{
	static const client_frame_t empty[UPDATE_BACKUP];
	const byte *start = (const byte *)&svs;
	unsigned long long h = 0xcbf29ce484222325ULL;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		client_t *cl = &svs.clients[i];
		uintptr_t id = pointer_id (cl->edict);
		h = fnv (start, (const byte *)&cl->edict - start, h);
		h = fnv (&id, sizeof id, h);
		start = (const byte *)(&cl->edict + 1);
		h = fnv (start, (const byte *)&cl->frames - start, h);
		CHECK (!memcmp (cl->frames, empty, sizeof empty));
		start = (const byte *)(&cl->frames + 1);
	}
	return fnv (start, (const byte *)(&svs + 1) - start, h);
}

static void snapshot (void)
{
	int i;
	if (!obs)
		return;
	obs->sv = sv;
	normalise (&obs->sv);
	obs->svs_hash = static_hash ();
	obs->globals = sv_globals;
	/* sv_globals_t is a table of pointers into the two progs arrays. */
	for (size_t off = 0; off < sizeof obs->globals; off += sizeof (void *)) {
		byte *slot = (byte *)&obs->globals + off;
		void *p;
		memcpy (&p, slot, sizeof p);
		uintptr_t id = pointer_id (p);
		memcpy (slot, &id, sizeof id);
	}
	for (i = 0; i < NPROGS; i++) {
		obs->progs_old[i] = progs_old[i].i;
		obs->progs_new[i] = progs_new[i].i;
	}
	for (i = 0; i < NCVARS; i++) {
		obs->cvar[i].value = cvars[i]->value;
		obs->cvar[i].integer = cvars[i]->integer;
		q_strlcpy (obs->cvar[i].string, cvars[i]->string, sizeof obs->cvar[i].string);
	}
	obs->host_client = host_client - svs.clients;
	obs->realtime = realtime;
	obs->frametime = host_frametime;
	obs->pr_edict_size = pr_edict_size;
	/* Direct baseline calls mutate the previous map's edicts, not the
	 * hunk. Capture those writes even when a lookup or flush kills us. */
	if (fx.kind == BASELINE) {
		obs->arena_used = (size_t) sv.num_edicts * pr_edict_size;
		memcpy (obs->arena, old_edicts, obs->arena_used);
	} else {
		obs->arena_used = arena_high;
		memcpy (obs->arena, arena, arena_high);
	}
}

/* ---- recorders ---- */
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	char text[512];
	va_list args;
	va_start (args, fmt);
	vsnprintf (text, sizeof text, fmt, args);
	va_end (args);
	logf_ ("CON %u %s", flags, text);
	state ("  after CON");
}

static int in_checked_call;
#define FATAL(fn, code) void fn (const char *fmt, ...) { \
	CHECK (!in_checked_call); \
	char text[512]; va_list args; \
	va_start (args, fmt); vsnprintf (text, sizeof text, fmt, args); va_end (args); \
	logf_ (#fn " %s\n", text); state ("  at " #fn); \
	if (obs) obs->fatal = code; \
	snapshot (); leave (code); }
FATAL (SV_Error, 3)
FATAL (Sys_Error, 4)

void *Hunk_AllocName (int size, const char *name)
{
	size_t n = ((size_t) size + 15) & ~(size_t) 15;
	byte *p;
	logf_ ("Hunk_AllocName %d %s @%zu\n", size, name, arena_low);
	if (!strcmp (name, "edicts")) {
		/* A tighter EDICT_NUM bound neither shrinks the arena nor gets reset. */
		CHECK (size == MAX_EDICTS * pr_edict_size);
		CHECK (sv_max_edicts == fx.max_edicts);
	}
	if (size < 0 || n > ARENA - arena_low)
		Sys_Error ("harness hunk exhausted: %d", size);
	p = arena + arena_low;
	memset (p, fx.dirty_hunk ? 0xa5 : 0, n);
	arena_low += n;
	if (arena_low > arena_high)
		arena_high = arena_low;
	return p;
}

void Hunk_FreeToLowMark (int mark)
{
	logf_ ("Hunk_FreeToLowMark %d\n", mark);
	arena_low = mark;
}

void Mod_ClearAll (void)	{ state ("Mod_ClearAll"); }
void SV_ResolveAlphaField (void){ state ("SV_ResolveAlphaField"); }
void SV_ClearWorld (void)	{ state ("SV_ClearWorld"); }
void SV_ProgStartFrame (void)
{
	state ("SV_ProgStartFrame");
	/* First QC frame: observe the world and player slots before
	 * ED_LoadFromFile's fixture overwrites fields in all of them. */
	logf_ ("reserved edicts %016llx\n", fnv (sv.edicts,
	       (MAX_CLIENTS + 1) * pr_edict_size, 0xcbf29ce484222325ULL));
}
void SV_FindModelNumbers (void)	{ state ("SV_FindModelNumbers"); }
void SV_SetMoveVars (void)	{ state ("SV_SetMoveVars"); }
void SV_Physics (void)		{ state ("SV_Physics"); }

qboolean Host_LoadHWStrings (void)
{
	state ("Host_LoadHWStrings");
	return fx.strings_ok;
}

const char *Host_GetString (int idx)
{
	logf_ ("Host_GetString %d\n", idx);
	return hwstrings[(unsigned) idx % 4];
}

const char *PR_GetString (int num)
{
	logf_ ("PR_GetString %d\n", num);
	if (num < 0) {
		CHECK (-num - 1 < engine_count);
		return engine_strings[-num - 1];
	}
	if (num == 1000)
		return NULL;
	return num < NNAMES ? names[num] : "?bad";
}

int PR_SetEngineString (const char *s)
{
	logf_ ("PR_SetEngineString \"%s\"\n", s);
	/* The VM retains the model's name pointer, not a copy of sv.modelname.
	 * HW marks the world live here but does not clear H2's progs fields. */
	if (s == world.name)
		logf_ ("world edict at registration %016llx\n",
		       fnv (sv.edicts, pr_edict_size, 0xcbf29ce484222325ULL));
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

static float odd_float (void)
{
	/* past the int range on purpose: x86 converts those to INT_MIN */
	static const float edge[] = {
		0, -0.0f, 1, -1, 0.5f, 2.555f, 255.9f, 256, 1e10f, -1e10f, 2147483648.0f,
		-2147483904.0f, 21474836.0f, 21474837.0f, 8421504.0f, 3.4e38f, 0.00390625f,
		3e9f, -3e9f, 2147483520.0f, -2147483648.0f, 8388608.5f, 0.999f
	};
	switch (rnd () % 8) {
	case 0: return edge[rnd () % (sizeof edge / sizeof edge[0])];
	case 1:
		if (fx.float_mode == 1)
			return edge[rnd () % (sizeof edge / sizeof edge[0])];
		if (fx.float_mode == 0 && chance (50))
			return NAN;
		return chance (50) ? INFINITY : -INFINITY;
	case 2: return (float) ((int) (rnd () % 600) - 300) / 7.0f;
	case 3: return (float) (rnd () % 4);
	default: return (float) ((int) (rnd () % 512) - 128);
	}
}

void PR_LoadProgs (void)
{
	int i;
	state ("PR_LoadProgs");
	pr_edict_size = fx.edict_size;
	for (i = 0; i < NPROGS; i++)
		progs_new[i].f = (float) (i * 3 + 1) / 4.0f;
	sv_globals.self = &progs_new[1].i;
	sv_globals.SetChangeParms = &progs_new[2].i;
	sv_globals.mapname = &progs_new[3].i;
	sv_globals.startspot = &progs_new[4].i;
	sv_globals.serverflags = &progs_new[5].f;
	sv_globals.coop = &progs_new[6].f;
	sv_globals.deathmatch = &progs_new[7].f;
	sv_globals.randomclass = &progs_new[8].f;
	sv_globals.damageScale = &progs_new[9].f;
	sv_globals.shyRespawn = &progs_new[10].f;
	sv_globals.spartanPrint = fx.no_spartan ? NULL : &progs_new[11].f;
	sv_globals.meleeDamScale = &progs_new[12].f;
	sv_globals.manaScale = &progs_new[13].f;
	sv_globals.tomeMode = &progs_new[14].f;
	sv_globals.tomeRespawn = &progs_new[15].f;
	sv_globals.w2Respawn = &progs_new[16].f;
	sv_globals.altRespawn = &progs_new[17].f;
	sv_globals.fixedLevel = &progs_new[18].f;
	sv_globals.autoItems = &progs_new[19].f;
	sv_globals.dmMode = &progs_new[20].f;
	sv_globals.easyFourth = &progs_new[21].f;
	sv_globals.patternRunner = &progs_new[22].f;
	sv_globals.max_players = fx.no_maxplayers ? NULL : &progs_new[23].f;
	sv_globals.parm = &progs_new[40].f;
}

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	int i, h = host_client - svs.clients;
	logf_ ("PR_ExecuteProgram %d %s self %d client %d\n", fnum, funcname, *sv_globals.self, h);
	state ("  in PR_ExecuteProgram");
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		sv_globals.parm[i] = (float) (fnum * 7 + *sv_globals.self + i) * 0.25f;
	/* SetChangeParms may move host_client; C's loop then walks on from there.
	 * Only backwards, so the walk stays inside svs.clients. */
	if (fx.move_client && h > 0 && (rnd () & 1))
		host_client = &svs.clients[h - 1 - rnd () % h];
}

typedef void (*host_error_t) (const char *, ...);

static edict_t *lookup_edict (int n, host_error_t error)
{
	logf_ ("EDICT_NUM %d\n", n);
	if (n < 0 || n >= sv_max_edicts) {
		error ("%s: bad number %i", "EDICT_NUM", n);
		return NULL;
	}
	return (edict_t *) ((byte *) sv.edicts + n * pr_edict_size);
}

edict_t *EDICT_NUM (int n)
{
	return lookup_edict (n, SV_Error);
}

static qmodel_t *lookup_model (const char *name, qboolean crash, host_error_t error)
{
	logf_ ("Mod_ForName \"%s\" %d\n", name, crash);
	if (name[0] == '*')
		return &submodels[atoi (name + 1) % NSUB];
	if (fx.missing_world && crash) {
		error ("Mod_NumForName: %s not found", name);
		return NULL;
	}
	CHECK (!strcmp (name, world_name));
	return &world;
}

qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	return lookup_model (name, crash, SV_Error);
}

#ifdef VM_CALLBACKS
static char diagnostic[512];

void VM_RecordHostError (const char *fmt, ...)
{
	va_list args;
	CHECK (in_checked_call && !diagnostic[0]);
	va_start (args, fmt);
	vsnprintf (diagnostic, sizeof diagnostic, fmt, args);
	va_end (args);
}

edict_t *SvSpawnHw_TryBaselineEdict (int n)
{
	return lookup_edict (n, VM_RecordHostError);
}

qmodel_t *SvSpawnHw_TryWorld (const char *name)
{
	return lookup_model (name, true, VM_RecordHostError);
}
#endif

byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	int n = leaf - leaves;
	CHECK (model == &world && n >= 0 && n <= world.numleafs);
	if (obs) {
		obs->pvs_calls++;
		obs->pvs_hash = fnv (&n, sizeof n, obs->pvs_hash ^ obs->pvs_calls);
	}
	return n ? pvs_rows + (size_t) (n - 1) * pvs_stride : novis;
}

void Cvar_Set (const char *name, const char *value)
{
	int i;
	logf_ ("Cvar_Set %s \"%s\"\n", name, value);
	for (i = 0; i < NCVARS; i++)
		if (!strcmp (cvars[i]->name, name)) {
			cvars[i]->string = value;
			cvars[i]->value = (float) atof (value);
			cvars[i]->integer = atoi (value);
		}
	state ("  after Cvar_Set");
}

void Cvar_SetValue (const char *name, const float value)
{
	int i;
	logf_ ("Cvar_SetValue %s %a\n", name, value);
	for (i = 0; i < NCVARS; i++)
		if (!strcmp (cvars[i]->name, name)) {
			cvars[i]->value = value;
			cvars[i]->integer = (int) value;
		}
}

void Info_SetValueForKey (char *s, const char *key, const char *value, size_t maxsize)
{
	logf_ ("Info_SetValueForKey %s %s \"%s\" %zu\n", s == svs.info ? "svs.info" : "?", key, value, maxsize);
	q_snprintf (s, maxsize, "\\%s\\%s", key, value);
}

/* ---- the case's world ---- */

/* #1131 and the sv_multicast_hw fixture: 65 leaves, 1 <-> 65 <-> 8 <-> 9,
 * so the last visible leaf both has a row and joins the PHS expansion. */
static void last_leaf_row (byte *row, int n)
{
	memset (row, 0, pvs_stride);
	row[(n - 1) / 8] |= 1 << ((n - 1) % 8);
	if (n == 1 || n == 8) row[8] |= 1;
	if (n == 65) row[0] |= 129;
	if (n == 8) row[1] |= 1;
	if (n == 9) row[0] |= 128;
	row[8] |= 0xfe;		/* bits past leaf 65, which must be masked */
}

static void build_pvs (void)
{
	int n, b, num = world.numleafs;
	size_t used = (size_t) (num > 0 ? num + 7 : 7) >> 3;
	free (pvs_rows);
	if (num > MAXLEAFS)	/* SV_CalcPHS refuses it before any row */
		num = 0;
	pvs_stride = used + 8;
	pvs_rows = malloc (pvs_stride * (size_t) (num > 0 ? num : 1));
	CHECK (pvs_rows);
	for (n = 1; n <= num; n++) {
		byte *row = pvs_rows + (size_t) (n - 1) * pvs_stride;
		if (fx.shape == 1) {
			last_leaf_row (row, n);
			continue;
		}
		for (b = 0; b < (int) pvs_stride; b++) {
			unsigned r = rnd ();
			if (fx.density >= 1) r &= rnd ();
			if (fx.density >= 2) r &= rnd ();
			if (fx.density >= 3) r &= rnd () & rnd ();
			row[b] = fx.shape == 2 ? 0xff : fx.shape == 3 ? 0 : (byte) r;
		}
		if (chance (70))
			row[(n - 1) >> 3] |= 1 << ((n - 1) & 7);
	}
}

/* Sparse slots give both shorts a nonzero high byte. A player with a
 * visible model and one with no model must both use the paladin. */
enum { LAST_ENTITY = 257, RECORD_BYTES = 20 };
static void baseline_entities (void)
{
	int n;
	for (n = 0; n <= LAST_ENTITY; n++) {
		edict_t *e = (edict_t *) (old_edicts + n * pr_edict_size);
		e->free = n != 0 && n != 1 && n != MAX_CLIENTS &&
			  n != MAX_CLIENTS + 1 && n != LAST_ENTITY;
		if (e->free)
			continue;
		e->v.model = n == LAST_ENTITY && fx.baseline == NO_MODEL ? 5 : 2;
		e->v.modelindex = n == MAX_CLIENTS || n == MAX_CLIENTS + 1 ? -0.0f : 7;
		e->v.frame = 259.75f;
		e->v.skin = -2.5f;
		e->v.scale = 0.29f;	/* 28 in double, 29 if multiplied in float */
		e->v.drawflags = 0x156;
		e->v.abslight = 1.5f;
		e->v.origin[0] = 32.125f;
		e->v.origin[1] = -1.25f;
		e->v.origin[2] = 3;
		e->v.angles[0] = 90;
		e->v.angles[1] = -90;
		e->v.angles[2] = 180;
		/* Distinguish untouched fields from a zero assignment. */
		e->baseline.colormap = e->baseline.modelindex = -1;
		e->baseline.scale = e->baseline.drawflags = e->baseline.abslight = -1;
		if (n == LAST_ENTITY && fx.baseline == PACKETS) {
			e->v.modelindex = NAN;
			e->v.frame = INFINITY;
			e->v.skin = -INFINITY;
			e->v.scale = NAN;
			e->v.drawflags = 2147483648.0f;
			e->v.abslight = 1e10f;
		}
	}
	sv.model_precache[2] = names[2];
}

static void fill_entities (void)
{
	int e, i;
	for (e = 0; e < fx.num_edicts && e < MAX_EDICTS; e++) {
		edict_t *ent = (edict_t *) ((byte *) sv.edicts + e * pr_edict_size);
		if (e) {
			ent->free = chance (12);
			ent->v.modelindex = chance (30) ? (chance (50) ? 0 : -0.0f) : odd_float ();
			ent->v.model = chance (5) ? 1000 : chance (8) ? NNAMES + 3 : (int) (rnd () % NNAMES);
			if (!fx.unprecached && ent->v.model >= 0 && ent->v.model < NNAMES &&
			    (ent->v.model == 5 || ent->v.model >= 8))
				ent->v.model = 2;
			if (!fx.unprecached && ent->v.model == NNAMES + 3)
				ent->v.model = 0;
		}
		for (i = 0; i < 3; i++) {
			ent->v.origin[i] = chance (10) ? odd_float () : (float) ((int) (rnd () % 8000) - 4000) / 8.0f;
			ent->v.angles[i] = chance (10) ? odd_float () : (float) (rnd () % 720) - 360.0f;
		}
		ent->v.frame = odd_float ();
		ent->v.skin = odd_float ();
		ent->v.scale = chance (40) ? 0 : chance (50) ? (float) (rnd () % 400) / 100.0f : odd_float ();
		ent->v.drawflags = odd_float ();
		ent->v.abslight = chance (50) ? (float) (rnd () % 101) / 100.0f : odd_float ();
		ent->v.message = 0;
	}
}

static void fill_precache (void)
{
	int i, n = 0, first = world.numsubmodels > 1 ? world.numsubmodels + 1 : 2;
	static const int pick[] = { 1, 2, 3, 4, 6, 7 };
	if (fx.full_precache) {
		for (i = first; i < MAX_MODELS; i++)
			sv.model_precache[i] = filler;
		if (fx.paladin_last)
			sv.model_precache[MAX_MODELS - 1] = names[1];
		return;
	}
	/* every name the entities use, unless the case wants a miss */
	if (!fx.unprecached)
		for (i = 0; i < 6 && first + n < MAX_MODELS; i++)
			sv.model_precache[first + n++] = names[pick[(i + fx.seed) % 6]];
	for (i = 0; i < fx.precache_count && first + n < MAX_MODELS; i++)
		sv.model_precache[first + n++] = names[pick[(i * 5 + fx.seed) % 6]];
}

static void fill_signon (void)
{
	int i, k = fx.start_signon;
	for (i = 0; i < k - 1; i++) {
		sv.signon_buffer_size[i] = sizeof sv.signon_buffers[0] - 50 - i;
		memset (sv.signon_buffers[i], 0x40 + i, sizeof sv.signon_buffers[0]);
	}
	sv.num_signon_buffers = k;
	sv.signon.data = sv.signon_buffers[k - 1];
	sv.signon.cursize = fx.prefill;
	for (i = 0; i < fx.prefill; i++)
		sv.signon.data[i] = (byte) (i * 13 + k);
}

void ED_LoadFromFile (const char *data)
{
	logf_ ("ED_LoadFromFile \"%s\"\n", data);
	state ("  in ED_LoadFromFile");
	sv.num_edicts = fx.num_edicts;
	fill_entities ();
	fill_precache ();
	fill_signon ();
}

#ifdef VM_CALLBACKS
enum spawn_step { COMPLETE, CHANGE_PARMS, START_FRAME, LOAD_ENTITIES, SETTLE_ONE, SETTLE_TWO };
static const char *const failure[] = {
	NULL, "HW SetChangeParms", "HW StartFrame", "HW worldspawn", "HW settle one", "HW settle two"
};
static int fail_step, failed_step, settling, saved;
static size_t failed_log;
static double failed_time;
static unsigned long long failed_server;

static unsigned long long server_hash (void)
{
	return fnv (&svs, sizeof svs, fnv (&sv, sizeof sv, 0xcbf29ce484222325ULL));
}

static int vm_step (int step)
{
	if (step != fail_step || failed_step)
		return 0;
	failed_step = step;
	failed_log = obs->loglen;
	failed_time = realtime;
	failed_server = server_hash ();
	return -1;
}

int PR_TryExecuteProgram (func_t fnum, const char *funcname)
{
	CHECK (!strcmp (funcname, "SetChangeParms"));
	PR_ExecuteProgram (fnum, funcname);
	saved++;
	return vm_step (CHANGE_PARMS);
}

int Phys_TryProgStartFrame (void)
{
	SV_ProgStartFrame ();
	return vm_step (START_FRAME);
}

int ED_TryLoadFromFile (const char *data)
{
	ED_LoadFromFile (data);
	settling = 0;
	return vm_step (LOAD_ENTITIES);
}

int Phys_TryPhysicsHw (void)
{
	SV_Physics ();
	return vm_step (SETTLE_ONE + settling++);
}

static void checked_invoke (void)
{
	int status, index = -1;
	in_checked_call = 1;
	switch (fx.kind) {
	case SPAWN:
		if (fail_step)
			svs.clients[0].state = cs_spawned;
		status = SV_TrySpawnServer (fx.server, fx.null_startspot ? NULL : fx.startspot);
		break;
	case MODELINDEX:
		status = SV_TryModelIndex (fx.probe, &index);
		if (status)
			CHECK (index == -1);
		else
			logf_ ("-> %d\n", index);
		break;
	case FLUSH:
		status = SV_TryFlushSignon ();
		break;
	case CALCPHS:
		status = SvSpawnHw_TryCalcPHS ();
		break;
	case BASELINE:
		status = SvSpawnHw_TryCreateBaseline ();
		break;
	default:
		abort ();
	}
	in_checked_call = 0;
	CHECK (!!status == !!(fail_step || diagnostic[0]));
	if (fail_step) {
		CHECK (!diagnostic[0]);
		CHECK (failed_step == fail_step && !!saved == (fx.initial_state == ss_active));
		CHECK (settling == (fail_step > LOAD_ENTITIES ? fail_step - LOAD_ENTITIES : 0));
		CHECK (!obs->truncated && obs->loglen == failed_log && realtime == failed_time);
		CHECK (server_hash () == failed_server);
		VM_CheckDisposition (failure[failed_step]);
	} else if (status) {
		/* C owns delivery. Snapshot only after Rust returned, so any
		 * resumed writes or extra calls differ from the fatal C oracle. */
		VM_CheckDisposition (diagnostic);
		SV_Error ("%s", diagnostic);
	}
}
#endif

/* ---- cases ---- */
static void make_fixture (enum kind kind, unsigned seed)
{
	static const int leafcounts[] = { 1, 2, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 66, 127, 129 };
	memset (&fx, 0, sizeof fx);
	fx.kind = kind;
	fx.seed = seed;
	rng_state = seed * 2654435761u + 0x9e3779b9u + kind;
	if (!rng_state)
		rng_state = 1;
	switch (rnd () % 10) {
	case 0: case 1: case 2: fx.numleafs = leafcounts[rnd () % (sizeof leafcounts / sizeof leafcounts[0])]; break;
	case 3: fx.numleafs = 1 + rnd () % 1500; break;
	case 4: fx.numleafs = chance (5) ? 1000 + rnd () % 3100 : 1 + rnd () % 300; break;
	default: fx.numleafs = 1 + rnd () % 300; break;
	}
	if (chance (2))
		fx.numleafs = chance (50) ? 0 : chance (50) ? -(int) (rnd () % 5) - 1 : MAX_MAP_LEAFS + 1 + rnd () % 3;
	fx.shape = chance (5) ? 2 : chance (3) ? 3 : 0;
	fx.density = fx.numleafs > 400 ? 3 : (int) (rnd () % 4);
	fx.numsubmodels = chance (5) ? 0 : chance (3) ? MAX_MODELS - 1 : 1 + rnd () % 40;
	fx.missing_world = chance (2);
	fx.strings_ok = !chance (2);
	fx.edict_size = (int) sizeof (edict_t) + 4 * (int) (rnd () % EDICT_EXTRA);
	fx.temp_edicts = chance (3) ? MAX_EDICTS : (int) (rnd () % 40);
	fx.max_edicts = chance (90) ? MAX_EDICTS : MAX_CLIENTS + 1 + (int) (rnd () % 300);
	fx.num_edicts = chance (5) ? MAX_EDICTS : chance (3) ? fx.max_edicts + 1 : MAX_CLIENTS + 1 + (int) (rnd () % 200);
	if (fx.num_edicts > MAX_EDICTS)
		fx.num_edicts = MAX_EDICTS;
	fx.hunklevel = chance (50) ? 0 : 16 * (int) (1 + rnd () % 256);
	fx.no_spartan = chance (20);
	fx.no_maxplayers = chance (20);
	fx.null_startspot = chance (30);
	fx.move_client = chance (20);
	fx.precache_count = (int) (rnd () % 12);
	fx.full_precache = chance (3);
	fx.paladin_last = chance (50);
	fx.unprecached = chance (4);
	fx.prefill = chance (50) ? 0 : (int) (rnd () % sizeof sv.signon_buffers[0]);
	fx.start_signon = chance (70) ? 1 : 1 + (int) (rnd () % (MAX_SIGNON_BUFFERS - 1));
	fx.initial_state = (int) (rnd () % 3);
	fx.float_mode = (int) (seed % 3);
	/* The engine's hunk is zeroed, so bits past leaf num in a row's padding
	 * never occur there; both sides must still skip them alike. */
	fx.dirty_hunk = chance (5);
	if (kind == FLUSH && chance (70))
		fx.prefill = (int) sizeof sv.signon_buffers[0] - 150 + (int) (rnd () % 150);
	if (chance (10))
		fx.start_signon = MAX_SIGNON_BUFFERS - 1;
	snprintf (fx.server, sizeof fx.server, chance (5) ?
		  "a_map_name_that_is_far_longer_than_the_sixty_four_bytes_sv_name_holds_%u" : "map%u",
		  rnd () % 1000);
	snprintf (fx.startspot, sizeof fx.startspot, chance (5) ?
		  "spot_%u_and_a_great_deal_more_text_than_sv_startspot_can_ever_hold_at_all" : "spot%u",
		  rnd () % 100);
	fx.probe = chance (5) ? NULL : chance (5) ? names[5] : names[rnd () % NNAMES];
	fx.message = chance (50) ? (float) (rnd () % 8) : odd_float ();
	fx.netname = (int) (rnd () % NNAMES);
	fx.string_count = (int) (rnd () % 6);
}

/* The server as the previous map left it: what every case starts from. */
static void setup (void)
{
	int i;
	memset (&sv, 0, sizeof sv);
	/* svs is 10 MB.  Every case forks from the same parent, so the fields
	 * set below are all a case needs: the rest is identical on both sides. */
	memset (arena, 0, arena_high);
	arena_low = arena_high = fx.hunklevel;
	for (i = 0; i < fx.hunklevel; i++)
		arena[i] = (byte) (i * 7 + 3);
	memset (old_edicts, 0, sizeof old_edicts);
	engine_count = 0;
	for (i = 0; i < NCVARS; i++) {
		cvars[i]->value = odd_float ();
		cvars[i]->integer = (int) (rnd () % 7) - 2;
		cvars[i]->string = "?";
	}
	coop.integer = chance (30);
	max_temp_edicts.integer = fx.temp_edicts;
	skill.integer = (int) (rnd () % 9) - 3;
	sv_max_edicts = fx.max_edicts;
	host_hunklevel = fx.hunklevel;
	host_string_count = fx.string_count;
	host_frametime = 0.0125;
	realtime = 100.0 + (double) (rnd () % 1000) / 3.0;
	pr_edict_size = fx.edict_size;
	for (i = 0; i < NPROGS; i++) {
		progs_old[i].f = odd_float ();
		progs_new[i].i = 0;
	}
	sv_globals.self = &progs_old[1].i;
	sv_globals.SetChangeParms = &progs_old[2].i;
	sv_globals.serverflags = &progs_old[5].f;
	sv_globals.parm = &progs_old[40].f;
	progs_old[2].i = (int) (rnd () % 100);

	strcpy (world.name, "maps/old.bsp");
	world.numleafs = fx.numleafs;
	world.leafs = leaves;
	world.numsubmodels = fx.numsubmodels;
	snprintf (entity_text, sizeof entity_text, "{ \"classname\" \"worldspawn\" } // %u", fx.seed);
	world.entities = entity_text;
	q_snprintf (world_name, sizeof world_name, "maps/%s.bsp", fx.server);
	strcpy (world.name, world_name);
	build_pvs ();

	sv.state = fx.initial_state;
	sv.edicts = (edict_t *) old_edicts;
	sv.worldmodel = &world;
	svs.spawncount = (int) (rnd () % 50);
	svs.serverflags = (int) rnd ();
	svs.changelevel_issued = true;
	strcpy (svs.info, "\\hostname\\test");
	for (i = 0; i < MAX_CLIENTS; i++) {
		client_t *cl = &svs.clients[i];
		cl->state = (client_state_t) (rnd () % 4);
		cl->edict = (edict_t *) (old_edicts + (i + 1) * fx.edict_size);
		cl->old_frags = (int) rnd ();
		cl->spawn_parms[3] = odd_float ();
	}
	host_client = &svs.clients[rnd () % MAX_CLIENTS];

	/* the direct cases need a loaded map */
	SZ_Init (&sv.signon, sv.signon_buffers[0], sizeof sv.signon_buffers[0]);
	sv.num_edicts = fx.num_edicts;
	sv.model_precache[0] = "";
	sv.model_precache[1] = world_name;
	for (i = 1; i < world.numsubmodels && i + 1 < MAX_MODELS; i++)
		sv.model_precache[1 + i] = localmodels[i];
	if (fx.baseline == RANDOM_ENTS) {
		fill_entities ();
		fill_precache ();
	} else {
		fill_precache ();
		baseline_entities ();
	}
	fill_signon ();
	((edict_t *) old_edicts)->v.message = fx.message;
	((edict_t *) old_edicts)->v.netname = fx.netname;
	((edict_t *) old_edicts)->v.model = PR_SetEngineString (world_name);
	((edict_t *) old_edicts)->v.modelindex = 1;
}

static void invoke (enum side side)
{
	const char *s;
#ifdef VM_CALLBACKS
	if (side == RUST_SIDE && fx.kind != LEVELNAME && fx.kind != SAVEPARMS) {
		checked_invoke ();
		return;
	}
#endif
	switch (fx.kind) {
	case SPAWN:
		CALL (SV_SpawnServer, fx.server, fx.null_startspot ? NULL : fx.startspot);
		break;
	case MODELINDEX:
		logf_ ("-> %d\n", CALL (SV_ModelIndex, fx.probe));
		break;
	case FLUSH:
		CALL (SV_FlushSignon);
		break;
	case LEVELNAME:
		s = CALL (SV_GetLevelname);
		logf_ ("-> %zu \"%s\"\n", (size_t)pointer_id (s), s ? s : "(null)");
		break;
	case SAVEPARMS:
		CALL (SV_SaveSpawnparms);
		break;
	case CALCPHS:
		CALL (SV_CalcPHSDoor);
		break;
	case BASELINE:
		CALL (SV_CreateBaselineDoor);
		break;
	default:
		break;
	}
}

enum { OK = 0, BY_SIGNAL = 1000 };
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
		obs->pvs_calls = 0;
		obs->pvs_hash = 0xcbf29ce484222325ULL;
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

#ifdef GENERATE
static void first_difference (const char *a, const char *b)
{
	size_t i = 0, line = 0;
	while (a[i] && a[i] == b[i]) {
		if (a[i] == '\n')
			line = i + 1;
		i++;
	}
	fprintf (stderr, "first log difference:\n  fast: %.200s\n  IEEE: %.200s\n", a + line, b + line);
}

/* everything a side leaves behind; 0 when the two agree byte for byte */
static const char *differs (const struct observation *c, const struct observation *r)
{
	if (c->truncated || r->truncated) return "a truncated log";
	if (c->loglen != r->loglen || memcmp (c->log, r->log, c->loglen)) return "call log";
	if (c->fatal != r->fatal) return "fatal";
	if (memcmp (&c->sv, &r->sv, sizeof c->sv)) return "sv";
	if (c->svs_hash != r->svs_hash) return "svs";
	if (memcmp (&c->globals, &r->globals, sizeof c->globals)) return "sv_globals";
	if (memcmp (c->progs_old, r->progs_old, sizeof c->progs_old)) return "old progs globals";
	if (memcmp (c->progs_new, r->progs_new, sizeof c->progs_new)) return "progs globals";
	if (memcmp (c->cvar, r->cvar, sizeof c->cvar)) return "cvars";
	if (c->host_client != r->host_client) return "host_client";
	if (memcmp (&c->realtime, &r->realtime, sizeof c->realtime)) return "realtime";
	if (memcmp (&c->frametime, &r->frametime, sizeof c->frametime)) return "host_frametime";
	if (c->pr_edict_size != r->pr_edict_size) return "pr_edict_size";
	if (c->pvs_calls != r->pvs_calls || c->pvs_hash != r->pvs_hash) return "Mod_LeafPVS calls";
	if (c->arena_used != r->arena_used || memcmp (c->arena, r->arena, c->arena_used))
		return fx.kind == BASELINE ? "baseline edicts" : "hunk";
	return NULL;
}

static int fastmath = 1;
static unsigned long long fast_cases[3], fast_differ[3];	/* by float_mode */
#endif

static void emit (const struct observation *o)
{
	CHECK (!o->truncated);
	unsigned long long h = fnv (o->log, o->loglen, 0xcbf29ce484222325ULL);
	h = fnv (&o->sv, offsetof (struct observation, arena) - offsetof (struct observation, sv) + o->arena_used, h);
	printf ("%u %d %d %016llx", fx.seed, fx.kind, o->fatal, h);
#ifndef GENERATE
	putchar ('@');
	if (fx.kind == FLUSH)
		printf ("%d %d %d %d %d", fx.start_signon, fx.prefill, o->sv.num_signon_buffers,
		        o->sv.signon.cursize, o->sv.signon_buffer_size[fx.start_signon - 1]);
#endif
	putchar ('\n');
}

static void record_fixture (void)
{
	struct observation *c = shared;
	enum kind kind = fx.kind;
	int cs = run_child (PRIMARY, c);
	CHECK (cs == c->fatal && (cs == 0 || cs == 3 || cs == 4));
#ifdef GENERATE
	struct observation *f = shared + 1;
	if (fastmath) {
		int fs;
		fs = run_child (FAST_SIDE, f);
		fast_cases[fx.float_mode]++;
		if (fs != cs || differs (f, c)) {
			fast_differ[fx.float_mode]++;
			if (getenv ("HARNESS_SHOW_FAST")) {
				const char *w = fs != cs ? "exit status" : differs (f, c);
				fprintf (stderr, "fast %s %u: %s\n", kind_name[kind], fx.seed, w);
				if (!strcmp (w, "call log"))
					first_difference (f->log, c->log);
			}
			phase = "-ffast-math C on a fixture without NaN";
			CHECK (fx.float_mode == 0);
		}
	}
#endif
	emit (c);
	comparisons++;
	kind_count[kind]++;
	if (cs && kind == SPAWN) {
		int o;
		for (o = 0; o < NOUTCOMES; o++)
			if (strstr (c->log, outcome[o]))
				outcome_count[o]++;
	}
	if (cs) {
		fatals++;
		kind_fatal[kind]++;
	}
	if (kind == SPAWN && !cs)
		spawns++;
}

static void baseline_boundary (enum baseline_case which, int below)
{
	/* Opcode, entity and model shorts, six scalar bytes, then three
	 * interleaved coord/angle triples. No alpha byte in HexenWorld. */
	static const byte records[][RECORD_BYTES] = {
		{22, 0,0, 1,0,     3,0,254,28,86,126,           1,1,64, 246,255,192, 24,0,128},
		{22, 1,0, 255,1,   3,1,254,28,86,126,           1,1,64, 246,255,192, 24,0,128},
		{22, MAX_CLIENTS,0, 255,1, 3,MAX_CLIENTS,254,28,86,126, 1,1,64, 246,255,192, 24,0,128},
		{22, 1,1, 2,0,     0,0,0,0,0,0,                 1,1,64, 246,255,192, 24,0,128}
	};
	const server_t *s = &shared->sv;
	const int before = which == NO_MODEL ? 3 : 1 + below;
	int k;
	make_fixture (BASELINE, 3 * which + below);
	phase = "baseline at signon boundary";
	fx.baseline = which;
	fx.float_mode = which == PACKETS ? 0 : 1;
	fx.num_edicts = LAST_ENTITY + 1;
	fx.max_edicts = MAX_EDICTS;
	fx.numsubmodels = 1;
	fx.full_precache = 1;
	fx.paladin_last = which != NO_PALADIN;
	/* At the last buffer a missing model must win over flush failure. */
	fx.start_signon = MAX_SIGNON_BUFFERS - (which == PACKETS ? 2 : 1);
	fx.prefill = sizeof sv.signon_buffers[0] - 100 - (which == NO_MODEL ? 3 : 1) * RECORD_BYTES - below;
	record_fixture ();
	k = fx.start_signon - 1;
	CHECK (!memcmp (s->signon_buffers[k] + fx.prefill, records, before * RECORD_BYTES));
	if (which == PACKETS) {
		CHECK (!shared->fatal && s->num_signon_buffers == fx.start_signon + 1);
		CHECK (s->signon_buffer_size[k] == fx.prefill + before * RECORD_BYTES);
		CHECK (s->signon.cursize == (4 - before) * RECORD_BYTES);
		CHECK (!memcmp (s->signon_buffers[k + 1], records + before, s->signon.cursize));
	} else {
		edict_t e;
		int n = which == NO_MODEL ? LAST_ENTITY : 1;
		CHECK (shared->fatal == 3 && s->num_signon_buffers == fx.start_signon);
		CHECK (s->signon.cursize == fx.prefill + before * RECORD_BYTES);
		CHECK (!s->signon_buffer_size[k]);
		memcpy (&e, shared->arena + n * fx.edict_size, sizeof e);
		CHECK (e.baseline.frame == 259 && e.baseline.skinnum == -2);
		CHECK (e.baseline.colormap == (n == 1));
		if (which == NO_BUFFER) {
			CHECK (strstr (shared->log, "MAX_SIGNON_BUFFERS-1"));
			CHECK (e.baseline.modelindex == MAX_MODELS - 1 && e.baseline.scale == 28);
			CHECK (e.baseline.drawflags == 0x156 && e.baseline.abslight == 126);
		} else {
			CHECK (strstr (shared->log, which == NO_MODEL ?
			       "model models/never.mdl not precached" : "model models/paladin.mdl not precached"));
			CHECK (e.baseline.modelindex == -1 && e.baseline.scale == -1);
			CHECK (e.baseline.drawflags == -1 && e.baseline.abslight == -1);
		}
	}
}

/* #1131's last-visible-leaf map, checked against the rows the multicast
 * fixture expects, in both the audit and the replay. */
static void expect_row (const byte *rows, int row, const int *leaf, int n)
{
	byte want[12] = {0};
	int i;
	for (i = 0; i < n; ++i)
		want[(leaf[i] - 1) / 8] |= 1 << ((leaf[i] - 1) % 8);
	CHECK (!memcmp (rows + row * 12, want, 12));
}
#define LEAVES(...) (const int[]){__VA_ARGS__}, (int)(sizeof((int[]){__VA_ARGS__}) / sizeof(int))

static void last_leaf (void)
{
	static const byte everything[12] = {255, 255, 255, 255, 255, 255, 255, 255, 1};
	struct observation *o = shared;
	{
		const byte *pvs, *phs;
		make_fixture (CALCPHS, 7);
		fx.numleafs = 65;
		fx.shape = 1;
		phase = "last visible leaf";
		memset (o, 0, offsetof (struct observation, log) + 1);
		obs = o;
		setup ();
		o->pvs_calls = 0;
		o->pvs_hash = 0xcbf29ce484222325ULL;
#ifdef GENERATE
		c_SV_CalcPHSDoor ();
#else
		SvSpawnHw_CalcPHS ();
#endif
		snapshot ();
		obs = NULL;
		pvs = sv.pvs;
		phs = sv.phs;
		CHECK (pvs && phs && phs - pvs >= 12 * 66);
		CHECK (!memcmp (pvs, everything, 12) && !memcmp (phs, everything, 12));
		expect_row (pvs, 1, LEAVES (1, 65));
		expect_row (pvs, 65, LEAVES (1, 8, 65));
		expect_row (phs, 1, LEAVES (1, 8, 65));
		expect_row (phs, 9, LEAVES (8, 9, 65));
		expect_row (phs, 65, LEAVES (1, 8, 9, 65));
		CHECK (strstr (o->log, "Average leafs visible / hearable / total: 1 / 1 / 65\n"));
	}
	emit (o);
	comparisons++;
}

#ifndef GENERATE
/* C indexes past sv.model_precache with MAX_MODELS or more submodels; the
 * Rust aborts.  Rust only. */
static void too_many_submodels (void)
{
	struct observation *r = shared + 1;
	int rs;
	make_fixture (SPAWN, 11);
	phase = "MAX_MODELS submodels (Rust only)";
	fx.numsubmodels = MAX_MODELS;
	fx.missing_world = 0;
	fx.strings_ok = 1;
	fx.numleafs = 9;
	{
		pid_t pid = fork ();
		int status;
		CHECK (pid >= 0);
		if (!pid) {
			obs = r;
			setup ();
			fx.numsubmodels = MAX_MODELS;
			invoke (RUST_SIDE);
			leave (0);
		}
		CHECK (waitpid (pid, &status, 0) == pid);
		rs = WIFSIGNALED (status) ? BY_SIGNAL + WTERMSIG (status) : WEXITSTATUS (status);
	}
	CHECK (rs == BY_SIGNAL + SIGABRT);
	aborts_checked++;
}
#endif

static void successful_map (void)
{
	make_fixture (SPAWN, 3);
	fx.numleafs = 1500;
	fx.density = 2;
	fx.shape = 0;
	fx.missing_world = 0;
	fx.strings_ok = 1;
	fx.num_edicts = 300;
	fx.max_edicts = MAX_EDICTS;
	fx.temp_edicts = 20;
	fx.full_precache = 0;
	fx.unprecached = 0;
	fx.prefill = 0;
	fx.start_signon = 1;
	fx.numsubmodels = 20;
	fx.move_client = 0;
}

static void spawn_boundaries (void)
{
	successful_map ();
#ifdef VM_CALLBACKS
	int change;
	for (change = 0; change <= 1; change++) {
		fx.initial_state = change ? ss_active : ss_dead;
		for (fail_step = change ? CHANGE_PARMS : START_FRAME; fail_step <= SETTLE_TWO; fail_step++) {
			phase = failure[fail_step];
			CHECK (run_child (RUST_SIDE, shared) == OK);
		}
	}
	fail_step = COMPLETE;
	fprintf (stderr, "outcomes: HW changelevel SetChangeParms, initial/changelevel StartFrame, worldspawn and both settles cancelled\n");
#endif

	/* The world record fills the last buffer to the flush threshold.
	 * The next player's missing model must win, even through spawn. */
	phase = "spawn baseline model before signon";
	/* These were changelevels after the final callback probe. The audit
	 * and plain replay have no probes to leave that state behind. */
	fx.initial_state = ss_active;
	fx.numleafs = 9;
	fx.full_precache = 1;
	fx.paladin_last = 0;
	fx.start_signon = MAX_SIGNON_BUFFERS - 1;
	fx.prefill = sizeof sv.signon_buffers[0] - 100 - RECORD_BYTES;
	record_fixture ();
	CHECK (shared->fatal == 3 && strstr (shared->log, "SV_ModelIndex: model models/paladin.mdl not precached"));
	CHECK (shared->sv.signon.cursize == fx.prefill + RECORD_BYTES);
	phase = "spawn baseline signon after successful lookup";
	fx.paladin_last = 1;
	record_fixture ();
	CHECK (shared->fatal == 3 && strstr (shared->log, "MAX_SIGNON_BUFFERS-1"));
}

static double bench (enum side side)
{
	clock_t start;
	int i, j;
	successful_map ();
	setup ();
	start = clock ();
	for (i = 0; i < 12; i++) {
		engine_count = 0;
		CALL (SV_SpawnServer, fx.server, fx.startspot);
		for (j = 0; j < 20000; j++)
			CALL (SV_ModelIndex, names[1 + j % 4]);
		sv.state = ss_active;
	}
	return (double) (clock () - start) / CLOCKS_PER_SEC;
}

int main (int argc, char **argv)
{
	unsigned seed, cases = argc > 1 ? (unsigned) atoi (argv[1]) : 3000;
	int k, i;
#ifdef GENERATE
	if (getenv ("HARNESS_FASTMATH") && !strcmp (getenv ("HARNESS_FASTMATH"), "0"))
		fastmath = 0;
#else
	phase = "facts layout";
	CHECK (SvSpawnHw_TargetFactsSize () == SvSpawnHw_RustFactsSize ());
#ifdef ENGINE_STORAGE
	phase = "initial shared edict ceiling";
	CHECK (sv_max_edicts == MAX_EDICTS);
#endif
#endif
	setvbuf (stdout, NULL, _IOLBF, 0);
	memset (novis, 0xff, sizeof novis);
	for (i = 0; i < MAX_MODELS; i++)
		sprintf (localmodels[i], "*%i", i);

	if (argc > 1 && !strcmp (argv[1], "bench")) {
		printf ("%.9f\n", bench (PRIMARY));
		return 0;
	}
#ifdef GENERATE
	if (argc > 1 && !strcmp (argv[1], "fast")) {
		printf ("%.9f\n", bench (FAST_SIDE));
		return 0;
	}
#endif
	shared = mmap (NULL, 2 * sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK (shared != MAP_FAILED);

	spawn_boundaries ();
	last_leaf ();
#ifndef GENERATE
	too_many_submodels ();
#endif
	baseline_boundary (PACKETS, 0);
	baseline_boundary (PACKETS, 1);
	baseline_boundary (NO_PALADIN, 0);
	baseline_boundary (NO_MODEL, 0);
	baseline_boundary (NO_BUFFER, 0);
	for (seed = 1; seed <= cases; seed++)
		for (k = 0; k < NKINDS; k++)
			if (k == SPAWN || seed <= cases / 3) {
				make_fixture ((enum kind) k, seed);
				phase = kind_name[k];
				record_fixture ();
			}

	fprintf (stderr, "%llu records in %llu children (%llu fatal), "
		"%llu completed spawns, last-visible-leaf fixture ok, %llu Rust-only abort\n",
		comparisons, children, fatals, spawns, aborts_checked);
	for (k = 0; k < NKINDS; k++)
		fprintf (stderr, "  %-10s %6llu cases, %5llu fatal\n", kind_name[k], kind_count[k], kind_fatal[k]);
	for (k = 0; k < NOUTCOMES; k++)
		fprintf (stderr, "  spawn fatal \"%s\": %llu\n", outcome[k], outcome_count[k]);
#ifdef GENERATE
	if (fastmath)
		fprintf (stderr, "  -ffast-math C differs from IEEE in %llu of %llu NaN-fixture cases, "
			"%llu of %llu finite, %llu of %llu infinity-without-NaN\n",
			fast_differ[0], fast_cases[0], fast_differ[1], fast_cases[1],
			fast_differ[2], fast_cases[2]);
#endif
	munmap (shared, 2 * sizeof *shared);

	phase = "floors";
	CHECK (spawns >= cases / 4 && kind_fatal[SPAWN] >= 10 && kind_fatal[MODELINDEX] >= 5);
	CHECK (kind_fatal[FLUSH] >= 5 && kind_fatal[CALCPHS] >= 3 && kind_fatal[BASELINE] >= 5);
	for (k = 0; k < NOUTCOMES; k++)
		CHECK (outcome_count[k] >= 1);

	return 0;
}
