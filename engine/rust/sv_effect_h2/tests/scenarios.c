/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Common scenario driver for Hexen II effects. The generator exercises
 * the IEEE original and audits the engine's fast-math variant. The replay
 * binary links only the shipping effect implementation and its adapter.
 *
 * Each case is set up in the parent from its seed: the effect table, the
 * QuakeC parameters, sv.time, sv_protocol and svs.js_protocol19, the
 * clients (active, origin, datagram), sv_ce_scale and sv_ce_max_size, the
 * message buffers (size, fill, allowoverflow) and, for the loaders, the
 * savegame text.  Each side then runs in a forked child, which serialises
 * what it left behind -- how it ended, every engine call it made (PR_RunError,
 * Host_Error, Sys_Error, CON_Printf, Hunk_Strdup, fclose) with its formatted
 * message, every byte of sv.Effects, the progs globals, every message
 * buffer's header and storage, the light styles, the lightstyle scratch
 * buffer, and the stream: the bytes written, or the position, EOF and error
 * flags and every byte still unread -- into shared memory, and the parent
 * records a digest of each group. Fatal calls record before exiting.
 *
 * Kinds: parse (PF_starteffect), update (a connecting client), save, load,
 * styles (SV_LoadLightstyles then SV_LoadEffects, as Host_Loadgame and the
 * map-save loader call them), and roundtrip (save, scribble the table,
 * load).  Before the random seeds, a directed sweep sends every type 0..255
 * through parse, update and save under every protocol the server speaks
 * (18, 19, jsHexen2's 19, 20, 21, 100) and from both kinds of buffer.
 *
 * The #1158 fixes change the Rust and the frozen C together, so comparing
 * them cannot see the fixes.  Each side is also held to them on its own:
 * check_1158() runs in every child, on every case, and the parent fails any
 * case where either side broke one (see its comment for the list).
 */
#define _GNU_SOURCE
#include "quakedef.h"
#include "../../sv_effect_target.h"
#include <dlfcn.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ORACLE(p) \
	void p##SV_ParseEffect (sizebuf_t *sb); \
	void p##SV_UpdateEffects (sizebuf_t *sb); \
	void p##SV_SaveEffects (FILE *FH); \
	void p##SV_LoadLightstyles (FILE *f, char str[32768]); \
	void p##SV_LoadEffects (FILE *FH);
enum side { PRIMARY, FAST_SIDE };
static const char *const side_name[] = { "primary", "fast-math C" };
#ifdef GENERATE
ORACLE ()
ORACLE (f_)
#define ENTRY(fn) (side == FAST_SIDE ? f_##fn : fn)
#else
extern const char *effect_file_error (sv_effect_file_result_t result, int writing, char (*buf)[128]);
static void finish_file (FILE *file, sv_effect_file_result_t result, int writing)
{
	char buf[128];
	const char *message = effect_file_error (result, writing, &buf);
	if (message) {
		if (!writing)
			fclose (file);
		Host_Error ("%s", message);
	}
}
static void SV_SaveEffects (FILE *file) { finish_file (file, SvEffect_Save (file), 1); }
static void SV_LoadEffects (FILE *file) { finish_file (file, SvEffect_Load (file), 0); }
static void SV_LoadLightstyles (FILE *file, char *buf)
{
	finish_file (file, SvEffect_LoadLightstyles (file, buf), 0);
}
#define ENTRY(fn) fn
#endif

size_t SvEffectH2_TargetFactsSize (void);
size_t SvEffectH2_RustFactsSize (void);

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

static const char *phase = "setup";
#define CHECK(x) do { if (!(x)) { \
	fprintf (stderr, "%s:%d: %s: CHECK failed: %s\n", __FILE__, __LINE__, phase, #x); \
	exit (1); } } while (0)

/* ---- the engine's storage ---- */
server_t	sv;
server_static_t	svs;
int		sv_protocol;
float		*pr_globals;
cvar_t	sv_ce_scale = {"sv_ce_scale", "0", CVAR_ARCHIVE};
cvar_t	sv_ce_max_size = {"sv_ce_max_size", "0", CVAR_ARCHIVE};

enum { NGLOBALS = 64, BUFMAX = 4096, DGMAX = 2048, ARENA = 12 << 20 };
static float globals[NGLOBALS];
static client_t clients[MAX_CLIENTS];
static edict_t ents[MAX_CLIENTS];
static byte rel_buf[BUFMAX], other_buf[BUFMAX];
static sizebuf_t other_sb;
static char style_str[32768];
static _Alignas(16) char arena[ARENA];
static size_t arena_used;

/* ---- the observation ---- */
enum { OUTMAX = 24 << 20, LOGMAX = 1 << 16 };
struct shared {
	size_t	len;
	long	position;	/* after return, or immediately before fclose */
	size_t	stream_at;
	int	fatal;
	unsigned violation;	/* #1158 invariants this side broke, check_1158() */
	char	first_fatal[160];
	int	nmarks;
	size_t	mark_at[64];
	char	mark[64][24];
	byte	data[OUTMAX];
};
static struct shared *shared;	/* primary and fast-math */
static struct shared *obs;	/* the child's */
static char logbuf[LOGMAX];
static size_t loglen;
static FILE *case_file;
static int case_file_closed;

static void logf_ (const char *fmt, ...) __attribute__((format (printf, 1, 2)));
static void logf_ (const char *fmt, ...)
{
	va_list ap;
	int n;
	if (loglen >= LOGMAX - 1)
		return;
	va_start (ap, fmt);
	n = vsnprintf (logbuf + loglen, LOGMAX - loglen, fmt, ap);
	va_end (ap);
	if (n > 0)
		loglen += (size_t) n < LOGMAX - loglen ? (size_t) n : LOGMAX - loglen - 1;
}

/* Remove the prefix from fast-math __thisfunc__ diagnostics. */
static void normalise (char *s)
{
	char *p;
	while ((p = strstr (s, "f_SV_")))
		memmove (p, p + 2, strlen (p + 2) + 1);
}

static void put (const void *p, size_t n)
{
	if (obs->len + n > OUTMAX) {
		fprintf (stderr, "observation overflow\n");
		leave (3);
	}
	memcpy (obs->data + obs->len, p, n);
	obs->len += n;
}
#define PUT(x)	put (&(x), sizeof (x))

/* names the section the next bytes belong to, for the failure report */
static void mark (const char *fmt, ...)
{
	va_list ap;
	if (obs->nmarks >= 64)
		return;
	obs->mark_at[obs->nmarks] = obs->len;
	va_start (ap, fmt);
	vsnprintf (obs->mark[obs->nmarks], sizeof obs->mark[0], fmt, ap);
	va_end (ap);
	obs->nmarks++;
}

static void put_buf (const sizebuf_t *b, size_t storage)
{
	PUT (b->allowoverflow);
	PUT (b->overflowed);
	PUT (b->maxsize);
	PUT (b->cursize);
	put (b->data, storage);
}

static enum kind { PARSE, UPDATE, SAVE, LOAD, STYLES, ROUNDTRIP, NKINDS } case_kind;
static const char *const kind_name[NKINDS] = {
	"parse", "update", "save", "load", "styles", "roundtrip"
};

/* What a load case must do, for check_1158(). */
enum { LOAD_ANY, LOAD_MUST_SUCCEED, LOAD_MUST_FAIL };
static int load_expect;
static int (*load_check) (void);	/* on a load that returned: 0 when right */
static int scan_slot;			/* the slot a starteffect scan finds */
static struct EffectT before_save[MAX_EFFECTS];	/* the table a roundtrip saved */

static int is_smoke (int type)
{
	switch (type) {
	case CE_WHITE_SMOKE: case CE_GREEN_SMOKE: case CE_GREY_SMOKE: case CE_RED_SMOKE:
	case CE_SLOW_WHITE_SMOKE: case CE_TELESMK1: case CE_TELESMK2: case CE_GHOST:
	case CE_REDCLOUD: case CE_ACID_MUZZFL: case CE_FLAMESTREAM: case CE_FLAMEWALL:
	case CE_FLAMEWALL2: case CE_ONFIRE:
		return 1;
	default:
		return 0;
	}
}

/* x as the save's "%f" writes it and the load's "%f" reads it back */
static int survived (float loaded, float saved)
{
	char text[512];
	float want;
	snprintf (text, sizeof text, "%f", (double) saved);
	want = strtof (text, NULL);
	return isnan (want) ? isnan (loaded) : loaded == want;
}

static int roundtrip_lost (void)
{
	int idx, k;
	for (idx = 0; idx < MAX_EFFECTS; idx++) {
		const struct EffectT *b = &before_save[idx], *a = &sv.Effects[idx];
		if (b->type == CE_TELEPORTERBODY) {
			for (k = 0; k < 3; k++)
				if (!survived (a->ef.Teleporter.velocity[0][k], b->ef.Teleporter.velocity[0][k]))
					return 1;
			if (!survived (a->ef.Teleporter.skinnum, b->ef.Teleporter.skinnum))
				return 1;
		}
		if (is_smoke (b->type) && !survived (a->ef.Smoke.frame, b->ef.Smoke.frame))
			return 1;
	}
	return 0;
}
static float return_before;		/* OFS_RETURN before the starteffect */

/* The #1158 invariants, on this side's own state as it ends:
 *   1  starteffect of CE_BONESHARD/CE_BONESHRAPNEL: avelocity is PARM2, the
 *      velocity, as stock spins the bones (#1201; PARM4 drew them frozen)
 *   2  a bad starteffect type (PR_RunError) left its slot unclaimed and
 *      OFS_RETURN as it was
 *   4  every SV_LoadEffects error closed the file
 *   8  a load ended as its fixture says it must: a well-formed save loads
 *      (any random one built from the C's own SV_SaveEffects, and every
 *      save-then-load), a short or garbled one fails
 *  16  a load that returned left the slots load_check() expects
 *  32  a save-then-load lost a teleporter body's velocity or skin, or a
 *      smoke's frame (items 2 and 3): each must come back as the save's
 *      "%f" printed it */
static unsigned check_1158 (int fatal)
{
	unsigned v = 0;
	int load_error = fatal && !strncmp (obs->first_fatal, "Host_Error: SV_LoadEffects", 26);
	if (case_kind == PARSE) {
		float r = globals[OFS_RETURN];
		if (!fatal && r >= 0 && r < MAX_EFFECTS) {
			const struct EffectT *e = &sv.Effects[(int) r];
			if ((e->type == CE_BONESHARD || e->type == CE_BONESHRAPNEL) &&
			    memcmp (e->ef.Missile.avelocity, &globals[OFS_PARM2], sizeof (vec3_t)))
				v |= 1;
		}
		if (fatal && strstr (obs->first_fatal, "SV_ParseEffect: bad type") && scan_slot < MAX_EFFECTS &&
		    (sv.Effects[scan_slot].type != 0 || memcmp (&globals[OFS_RETURN], &return_before, sizeof (float))))
			v |= 2;
	}
	if (case_kind == LOAD || case_kind == STYLES || case_kind == ROUNDTRIP) {
		if (load_error && !case_file_closed)
			v |= 4;
		if (case_kind == ROUNDTRIP && load_error)
			v |= 8;
		if (load_expect == LOAD_MUST_SUCCEED && fatal)
			v |= 8;
		if (load_expect == LOAD_MUST_FAIL && !load_error)
			v |= 8;
		if (load_check && !fatal && load_check ())
			v |= 16;
		if (case_kind == ROUNDTRIP && !fatal && roundtrip_lost ())
			v |= 32;
	}
	return v;
}

/* Everything the side left behind, then exit. */
__attribute__((noreturn)) static void finish (int fatal)
{
	int i;
	obs->violation = check_1158 (fatal);
	obs->len = 0;
	obs->nmarks = 0;
	obs->fatal = fatal;
	mark ("how it ended");
	put (&fatal, sizeof fatal);
	put (&loglen, sizeof loglen);
	mark ("the call log");
	put (logbuf, loglen);
	for (i = 0; i < MAX_EFFECTS; i += 32) {
		mark ("sv.Effects[%d..]", i);
		put (&sv.Effects[i], 32 * sizeof sv.Effects[0]);
	}
	mark ("the progs globals");
	put (globals, sizeof globals);
	mark ("sv.reliable_datagram");
	put_buf (&sv.reliable_datagram, BUFMAX);
	mark ("the other buffer");
	put_buf (&other_sb, BUFMAX);
	for (i = 0; i < MAX_CLIENTS; i++) {
		mark ("client %d's datagram", i);
		put_buf (&clients[i].datagram, DGMAX);
	}
	mark ("the light styles");
	for (i = 0; i < MAX_LIGHTSTYLES; i++) {
		ptrdiff_t at = sv.lightstyles[i] ? sv.lightstyles[i] - arena : -1;
		PUT (at);
		if (sv.lightstyles[i])
			put (sv.lightstyles[i], strlen (sv.lightstyles[i]) + 1);
	}
	mark ("the lightstyle buffer");
	put (style_str, sizeof style_str);
	PUT (arena_used);
	mark ("the stream");
	PUT (case_file_closed);
	if (case_file_closed)
		PUT (obs->position);
	else if (case_file) {
		int eof, err, c;
		fflush (case_file);
		obs->position = ftell (case_file);
		eof = feof (case_file);
		err = ferror (case_file);
		PUT (obs->position); PUT (eof); PUT (err);
		if (case_kind == SAVE || case_kind == ROUNDTRIP) {
			/* what was written: the whole file */
			rewind (case_file);
		}
		obs->stream_at = obs->len;
		while ((c = fgetc (case_file)) != EOF) {
			byte b = (byte) c;
			PUT (b);
		}
	}
	leave (fatal ? 1 : 0);
}

__attribute__((noreturn)) static void fatal_call (const char *who, const char *fmt, va_list ap)
{
	char msg[1024];
	vsnprintf (msg, sizeof msg, fmt, ap);
	normalise (msg);
	logf_ ("%s: %s\n", who, msg);
	snprintf (obs->first_fatal, sizeof obs->first_fatal, "%s: %.140s", who, msg);
	for (char *p = obs->first_fatal; *p; p++)
		if (*p == '\n')
			*p = '|';
	finish (1);
}

void PR_RunError (const char *error, ...)
{
	va_list ap;
	va_start (ap, error);
	fatal_call ("PR_RunError", error, ap);
}

void Host_Error (const char *error, ...)
{
	va_list ap;
	va_start (ap, error);
	fatal_call ("Host_Error", error, ap);
}

void Sys_Error (const char *error, ...)
{
	va_list ap;
	va_start (ap, error);
	fatal_call ("Sys_Error", error, ap);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	char msg[1024];
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (msg, sizeof msg, fmt, ap);
	va_end (ap);
	logf_ ("CON_Printf %u: %s", flags, msg);
}

void *Hunk_AllocName (int size, const char *name)
{
	logf_ ("Hunk_AllocName %d %s\n", size, name);
	finish (1);
}

char *Hunk_Strdup (const char *s, const char *name)
{
	size_t n = strlen (s) + 1;
	char *p;
	logf_ ("Hunk_Strdup %s %zu\n", name, n);
	if (arena_used + n > ARENA) {
		logf_ ("arena full\n");
		finish (1);
	}
	p = arena + arena_used;
	memcpy (p, s, n);
	arena_used += (n + 15) & ~(size_t) 15;
	return p;
}

/* Observe which stream the implementation closes; the C library's own
 * does the closing. */
int fclose (FILE *f)
{
	static int (*real) (FILE *);
	if (!real)
		real = (int (*) (FILE *)) dlsym (RTLD_NEXT, "fclose");
	if (f == case_file) {
		obs->position = ftell (f);
		logf_ ("fclose (case file)\n");
		case_file_closed = 1;
		/* A later gcov stream can reuse this FILE address during leave(). */
		case_file = NULL;
	} else {
		logf_ ("fclose (another stream)\n");
	}
	return real (f);
}

/* ---- randomness ---- */
static uint64_t rng;
static unsigned rnd (void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (unsigned) (rng >> 11);
}
static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static int between (int lo, int hi)	{ return lo + (int) (rnd () % (unsigned) (hi - lo + 1)); }

/* which kinds of value the case may hold */
static int float_mode;		/* 0 any, 1 finite only, 2 no NaN */
static int has_nan, has_inf;

static float special (void)
{
	static const float values[] = {
		NAN, INFINITY, -INFINITY, 3e9f, -3e9f, 2147483648.0f, -2147483648.0f,
		255.5f, 256.0f, -1.0f, -0.0f, 0.0f, 65535.0f, 65536.0f, -32769.0f,
		1e-40f, 4096.1f, -4096.1f, 3.4e38f
	};
	for (;;) {
		float v = values[rnd () % (sizeof values / sizeof values[0])];
		if (isnan (v) && float_mode)
			continue;
		if (isinf (v) && float_mode == 1)
			continue;
		if (isnan (v))
			has_nan = 1;
		if (isinf (v))
			has_inf = 1;
		return v;
	}
}

static float rfloat (float range)
{
	if (chance (6))
		return special ();
	if (chance (10))
		return (float) between (-8, 8);
	return ((float) (rnd () % 2000001) / 1000000.0f - 1.0f) * range;
}

/* ---- the effect types ---- */
static const int valid_types[] = {
	CE_RAIN, CE_FOUNTAIN, CE_QUAKE, CE_WHITE_SMOKE, CE_BLUESPARK, CE_YELLOWSPARK,
	CE_SM_CIRCLE_EXP, CE_BG_CIRCLE_EXP, CE_SM_WHITE_FLASH, CE_WHITE_FLASH,
	CE_YELLOWRED_FLASH, CE_BLUE_FLASH, CE_SM_BLUE_FLASH, CE_RED_FLASH, CE_SM_EXPLOSION,
	CE_LG_EXPLOSION, CE_FLOOR_EXPLOSION, CE_RIDER_DEATH, CE_BLUE_EXPLOSION,
	CE_GREEN_SMOKE, CE_GREY_SMOKE, CE_RED_SMOKE, CE_SLOW_WHITE_SMOKE, CE_REDSPARK,
	CE_GREENSPARK, CE_TELESMK1, CE_TELESMK2, CE_ICEHIT, CE_MEDUSA_HIT,
	CE_MEZZO_REFLECT, CE_FLOOR_EXPLOSION2, CE_XBOW_EXPLOSION, CE_NEW_EXPLOSION,
	CE_MAGIC_MISSILE_EXPLOSION, CE_GHOST, CE_BONE_EXPLOSION, CE_REDCLOUD,
	CE_TELEPORTERPUFFS, CE_TELEPORTERBODY, CE_BONESHARD, CE_BONESHRAPNEL,
	CE_FLAMESTREAM, CE_SNOW, CE_GRAVITYWELL, CE_BLDRN_EXPL, CE_ACID_MUZZFL,
	CE_ACID_HIT, CE_FIREWALL_SMALL, CE_FIREWALL_MEDIUM, CE_FIREWALL_LARGE,
	CE_LBALL_EXPL, CE_ACID_SPLAT, CE_ACID_EXPL, CE_FBOOM, CE_CHUNK, CE_BOMB,
	CE_BRN_BOUNCE, CE_LSHOCK, CE_FLAMEWALL, CE_FLAMEWALL2, CE_FLOOR_EXPLOSION3,
	CE_ONFIRE
};
#define NVALID	((int) (sizeof valid_types / sizeof valid_types[0]))
static int valid_type (void)	{ return valid_types[rnd () % NVALID]; }

/* the protocols a server speaks, as (sv_protocol, svs.js_protocol19) */
static const int protocols[][2] = {
	{ PROTOCOL_RAVEN_111, 0 }, { PROTOCOL_RAVEN_112, 0 }, { PROTOCOL_RAVEN_112, 1 },
	{ PROTOCOL_UQE_113, 0 }, { PROTOCOL_UH2_114, 0 }, { PROTOCOL_HEXENWAIL_1, 0 },
	/* and what no server runs, for the comparisons' edges */
	{ PROTOCOL_RAVEN_111, 1 }, { PROTOCOL_HEXENWAIL_1, 1 }, { 17, 0 }, { 0, 0 }
};
#define NPROTOCOLS	6	/* the first six are real */

/* One slot with a type and every word of the union random. */
static void fill_slot (int idx, int type, int expire_mode)
{
	struct EffectT *e = &sv.Effects[idx];
	size_t i, words = sizeof e->ef / 4;
	memset (e, 0, sizeof *e);
	e->type = type;
	for (i = 0; i < words; i++) {
		union { float f; int i; } w;
		if (chance (70))
			w.f = rfloat (2000);
		else {
			w.i = chance (50) ? between (-300, 300) : (int) (rnd () ^ (rnd () << 21));
			/* random bits read as a float may be a NaN or an infinity */
			if (isnan (w.f) && float_mode)
				w.i = 7;
			if (isinf (w.f) && float_mode == 1)
				w.i = 9;
			has_nan |= isnan (w.f);
			has_inf |= isinf (w.f);
		}
		memcpy ((byte *) &e->ef + 4 * i, &w, 4);
	}
	/* #1158: a body's velocity and skin, and a smoke's frame, are saved
	 * only when set, so cases need them unset too */
	if (type == CE_TELEPORTERBODY && chance (40)) {
		memset (e->ef.Teleporter.velocity[0], 0, sizeof (vec3_t));
		e->ef.Teleporter.skinnum = 0;
	}
	if (is_smoke (type) && chance (40))
		e->ef.Smoke.frame = 0;
	switch (expire_mode) {
	case 0: e->expire_time = 0; break;
	case 1: e->expire_time = (float) sv.time - (float) between (0, 5); break;
	case 2: e->expire_time = (float) sv.time + (float) between (1, 5); break;
	default: e->expire_time = rfloat (100); break;
	}
}

static void fill_table (int density, int invalid_pct)
{
	int idx;
	for (idx = 0; idx < MAX_EFFECTS; idx++) {
		if (!chance (density))
			continue;
		fill_slot (idx, chance (invalid_pct) ? between (-3, 300) : valid_type (), between (0, 3));
	}
}

static void setup_buf (sizebuf_t *b, byte *data, int storage)
{
	static const int sizes[] = { 8, 16, 40, 64, 200, 1024 };
	b->data = data;
	b->maxsize = chance (60) ? storage : sizes[rnd () % 6];
	b->cursize = chance (50) ? 0 : between (0, b->maxsize);
	b->allowoverflow = chance (80);
	b->overflowed = chance (10);
	b->name = NULL;
	memset (data, (int) (rnd () & 0xff), (size_t) storage);
}

/* The server around the call. */
static void setup_server (int protocol_choice, int sb_choice)
{
	int i;
	static const float scales[] = { 0, 1, 1, 0.5f, 2, 10, -1, 0.01f };
	static const float maxes[] = { 0, 0, 100, 1000, 30, -5, 4000 };

	memset (&sv, 0, sizeof sv);
	memset (&svs, 0, sizeof svs);
	memset (clients, 0, sizeof clients);
	memset (ents, 0, sizeof ents);
	memset (style_str, 0x5a, sizeof style_str);
	arena_used = 0;
	/* a whole sv.time half the time, so an expire_time can equal it */
	sv.time = chance (5) ? (double) special () : (double) between (0, 4000) +
		(chance (50) ? 0.0 : (double) (rnd () % 1000) / 1000.0);
	sv_protocol = protocols[protocol_choice][0];
	svs.js_protocol19 = protocols[protocol_choice][1];
	sv_ce_scale.value = chance (8) ? special () : scales[rnd () % 8];
	sv_ce_max_size.value = chance (8) ? special () : maxes[rnd () % 7];
	svs.maxclients = chance (5) ? between (-1, 0) : between (1, MAX_CLIENTS);
	svs.maxclientslimit = MAX_CLIENTS;
	svs.clients = clients;
	for (i = 0; i < MAX_CLIENTS; i++) {
		clients[i].active = chance (75);
		clients[i].edict = &ents[i];
		ents[i].v.origin[0] = rfloat (1200);
		ents[i].v.origin[1] = rfloat (1200);
		ents[i].v.origin[2] = rfloat (600);
		setup_buf (&clients[i].datagram, clients[i].datagram_buf, DGMAX);
	}
	setup_buf (&sv.reliable_datagram, rel_buf, BUFMAX);
	setup_buf (&other_sb, other_buf, BUFMAX);
	for (i = 0; i < NGLOBALS; i++)
		globals[i] = rfloat (1500);
	pr_globals = globals;
	(void) sb_choice;
}

static sizebuf_t *pick_sb (int sb_choice)
{
	switch (sb_choice) {
	case 0: return &sv.reliable_datagram;
	case 1: return &other_sb;
	default: return &clients[0].datagram;
	}
}

/* ---- savegame text ---- */
static char *text;
static size_t text_len, text_cap;

static void text_add (const char *s, size_t n)
{
	if (text_len + n + 1 > text_cap) {
		text_cap = (text_len + n + 1) * 2;
		text = realloc (text, text_cap);
		CHECK (text);
	}
	memcpy (text + text_len, s, n);
	text_len += n;
	text[text_len] = 0;
}
static void text_str (const char *s)	{ text_add (s, strlen (s)); }

/* The tested backend's save of one valid effect at slot idx, its "Effects:" line
 * dropped.  The table is the parent's; it is restored after. */
static void entry_text (int idx, int type, int protocol)
{
	static struct EffectT keep[MAX_EFFECTS];
	char *buf = NULL, *nl;
	size_t len = 0;
	FILE *m;
	int keep_protocol = sv_protocol;

	memcpy (keep, sv.Effects, sizeof keep);
	memset (sv.Effects, 0, sizeof sv.Effects);
	fill_slot (idx, type, between (0, 3));
	sv_protocol = protocol;
	m = open_memstream (&buf, &len);
	CHECK (m);
	SV_SaveEffects (m);
	fflush (m);
	nl = strchr (buf, '\n');
	CHECK (nl);
	text_add (nl + 1, len - (size_t) (nl + 1 - buf));
	fclose (m);
	free (buf);
	sv_protocol = keep_protocol;
	memcpy (sv.Effects, keep, sizeof keep);
}

/* Set by effects_text when it left the save as SV_SaveEffects wrote it. */
static int well_formed;

static void effects_text (void)
{
	int n = chance (10) ? between (0, 2) : between (1, 24), i, total = n;
	well_formed = 1;
	char line[64];
	static const char junk[] = " \n\r\t0123456789.-+eEnaifEfct:x";

	switch (rnd () % 30) {
	case 0: total = n + 1; break;
	case 1: total = n - 1; break;
	case 2: total = -1; break;
	case 3: total = MAX_EFFECTS + 1; break;
	case 4: total = MAX_EFFECTS; break;
	default: break;
	}
	if (total != n)
		well_formed = 0;
	if (chance (2))
		text_str ("Effects: x\n"), well_formed = 0;
	else if (chance (1))
		text_str ("Effect: 3\n"), well_formed = 0;
	else {
		snprintf (line, sizeof line, "Effects: %d\n", total);
		text_str (line);
	}
	for (i = 0; i < n; i++) {
		int idx = !chance (3) ? between (0, MAX_EFFECTS - 1) : (chance (50) ? -1 : MAX_EFFECTS);
		size_t start = text_len;
		int type = valid_type ();
		entry_text (idx < 0 || idx >= MAX_EFFECTS ? 0 : idx, type,
			    protocols[rnd () % NPROTOCOLS][0]);
		if (idx < 0 || idx >= MAX_EFFECTS) {
			well_formed = 0;
			/* rewrite the index in place */
			char *colon = strchr (text + start, ' ');
			char rest[4096];
			CHECK (colon);
			snprintf (rest, sizeof rest, "%s", strchr (colon + 1, ' '));
			text_len = start;
			snprintf (line, sizeof line, "Effect: %d", idx);
			text_str (line);
			text_str (rest);
		}
		if (chance (2)) {	/* a bad type in place of the real one */
			char *sp = strchr (text + start + 8, ' ');
			if (sp && sp[1] >= '0' && sp[1] <= '9')
				sp[1] = chance (50) ? '0' : 'x', well_formed = 0;
		}
	}
	if (chance (20)) {	/* a 1.11 smoke line cut at its frame length */
		text_str ("Effect: 7 4 0.000000: 1.0 2.0 3.0 4.0 5.0 6.0 0.25");
		text_str (chance (50) ? "\n" : chance (50) ? "\r\n\r\n" : "");
	}
	/* damage */
	switch (rnd () % 18) {
	case 0:
		if (text_len)
			text_len = rnd () % text_len, text[text_len] = 0;
		well_formed = 0;
		break;
	case 1: {
		int k, flips = between (1, 6);
		well_formed = 0;
		for (k = 0; k < flips && text_len; k++)
			text[rnd () % text_len] = junk[rnd () % (sizeof junk - 1)];
		break;
	}
	case 2: {	/* \r\n line ends */
		char *old = text;
		size_t old_len = text_len, j;
		text = NULL; text_len = text_cap = 0;
		for (j = 0; j < old_len; j++) {
			if (old[j] == '\n')
				text_add ("\r", 1);
			text_add (old + j, 1);
		}
		free (old);
		if (!text) text_add ("", 0);
		break;
	}
	default: break;
	}
	if (chance (50))
		text_str ("ENTITIES\n{\n\"classname\" \"worldspawn\"\n}\n");
}

static void styles_text (void)
{
	static const int counts[] = { 0, 1, 2, 63, 64, 65, 200, 255, 256, 257, 300 };
	static const char *const ws[] = { " ", "\n", "\r\n", "\t", "\n\n", " \n" };
	int n = chance (60) ? MAX_LIGHTSTYLES : chance (70) ? counts[rnd () % 11] : between (0, 300), i, k;
	int long_one = chance (3) ? between (0, n) : -1;
	char tok[24];

	for (i = 0; i < n; i++) {
		if (i == long_one) {
			int len = between (32760, 40000);
			for (k = 0; k < len; k++)
				text_add ((const char *) "abcdefgh" + (k & 7), 1);
		} else {
			int len = between (1, 20);
			for (k = 0; k < len; k++)
				tok[k] = (char) ('a' + rnd () % 26);
			if (chance (2))
				tok[0] = '#';
			text_add (tok, (size_t) len);
		}
		text_str (ws[rnd () % 6]);
	}
	if (chance (85))
		effects_text ();
}

/* ---- running one side ---- */
static struct fixture {
	enum kind kind;
	int sb_choice;
	int directed_type;	/* -1: random */
} fx;

static FILE *open_case_text (void)
{
	FILE *f = tmpfile ();
	CHECK (f);
	if (text_len)
		CHECK (fwrite (text, 1, text_len, f) == text_len);
	rewind (f);
	return f;
}

static void run_side (enum side side)
{
	void (*parse) (sizebuf_t *) = ENTRY(SV_ParseEffect);
	void (*update) (sizebuf_t *) = ENTRY(SV_UpdateEffects);
	void (*save) (FILE *) = ENTRY(SV_SaveEffects);
	void (*styles) (FILE *, char *) = ENTRY(SV_LoadLightstyles);
	void (*load) (FILE *) = ENTRY(SV_LoadEffects);

	obs = &shared[side];
	obs->first_fatal[0] = 0;
	loglen = 0;
	case_file = NULL;
	case_file_closed = 0;
	case_kind = fx.kind;
	switch (fx.kind) {
	case PARSE:
		for (scan_slot = 0; scan_slot < MAX_EFFECTS; scan_slot++)
			if (!sv.Effects[scan_slot].type || (sv.Effects[scan_slot].expire_time &&
			    sv.Effects[scan_slot].expire_time <= sv.time))
				break;
		return_before = globals[OFS_RETURN];
		parse (pick_sb (fx.sb_choice));
		break;
	case UPDATE:
		update (pick_sb (fx.sb_choice));
		break;
	case SAVE:
		case_file = tmpfile ();
		CHECK (case_file);
		save (case_file);
		break;
	case LOAD:
		case_file = open_case_text ();
		load (case_file);
		break;
	case STYLES:
		case_file = open_case_text ();
		styles (case_file, style_str);
		load (case_file);
		break;
	case ROUNDTRIP: {
		int i;
		case_file = tmpfile ();
		CHECK (case_file);
		memcpy (before_save, sv.Effects, sizeof before_save);
		save (case_file);
		logf_ ("saved %ld bytes\n", ftell (case_file));
		rewind (case_file);
		for (i = 0; i < (int) sizeof sv.Effects; i++)
			((byte *) sv.Effects)[i] = (byte) (i * 7 + 3);
		load (case_file);
		break;
	}
	default:
		break;
	}
	finish (0);
}

/* ---- outcome accounting ---- */
static unsigned long long observations, children, fatals, kind_count[NKINDS], kind_fatal[NKINDS];
#ifdef GENERATE
static unsigned long long fast_differ[3], fast_cases[3];
static int fastmath = 1;
#endif

/* outcomes each needing a floor */
static const char *const outcome[] = {
	"PR_RunError: MAX_EFFECTS reached",
	"PR_RunError: SV_ParseEffect: bad type",
	"PR_RunError: SV_SendEffect: bad type",
	"Sys_Error: ",		/* a buffer overflow with allowoverflow false */
	"Host_Error: SV_SaveEffects: bad type",
	"Host_Error: SV_LoadEffects: missing or invalid effect count",
	"Host_Error: SV_LoadEffects: bad index",
	"Host_Error: SV_LoadEffects: bad type",
	"Host_Error: SV_LoadEffects: truncated or malformed effect",
	"Host_Error: Truncated savefile: missing light style",
	"Host_Error: Incompatible version-5 save: 64 light styles, expected 256 (jsHexen2 layout)",
	"Host_Error: Incompatible version-5 save: 0 light styles",
};
#define NOUTCOMES	((int) (sizeof outcome / sizeof outcome[0]))
static unsigned long long outcome_count[NOUTCOMES];
static unsigned long long overflow_printed;

static int run_child (enum side side)
{
	int status;
	pid_t pid;
	fflush (NULL);
	pid = fork ();
	CHECK (pid >= 0);
	if (pid == 0) {
		alarm (60);
		run_side (side);
	}
	children++;
	CHECK (waitpid (pid, &status, 0) == pid);
	if (!WIFEXITED (status) || WEXITSTATUS (status) > 1) {
		fprintf (stderr, "%s: the %s side died (status 0x%x)\n", phase, side_name[side], status);
		exit (1);
	}
	return WEXITSTATUS (status);
}

static size_t first_difference (const struct shared *a, const struct shared *b)
{
	size_t i, n = a->len < b->len ? a->len : b->len;
	for (i = 0; i < n; i++)
		if (a->data[i] != b->data[i])
			return i;
	return n;
}

static const char *section (const struct shared *a, size_t at)
{
	int i;
	const char *name = "?";
	for (i = 0; i < a->nmarks; i++)
		if (a->mark_at[i] <= at)
			name = a->mark[i];
	return name;
}

static void report (const char *what, const struct shared *a, const struct shared *b, unsigned seed)
{
	size_t at = first_difference (a, b);
	fprintf (stderr, "  first difference in %s\n", section (a, at));
	fprintf (stderr, "FAIL: %s differ in case %s seed %u (directed type %d, protocol %d js %d, sb %d): "
		 "lengths %zu and %zu, first difference at byte %zu\n",
		 what, kind_name[fx.kind], seed, fx.directed_type, sv_protocol, svs.js_protocol19,
		 fx.sb_choice, a->len, b->len, at);
	fprintf (stderr, "  C ended: %s\n  other ended: %s\n",
		 a->first_fatal[0] ? a->first_fatal : "returned", b->first_fatal[0] ? b->first_fatal : "returned");
	{
		size_t ll;
		memcpy (&ll, a->data + sizeof (int), sizeof ll);
		fprintf (stderr, "  C log:\n%.*s", (int) (ll < 2000 ? ll : 2000), a->data + sizeof (int) + sizeof ll);
		memcpy (&ll, b->data + sizeof (int), sizeof ll);
		fprintf (stderr, "  other log:\n%.*s", (int) (ll < 2000 ? ll : 2000), b->data + sizeof (int) + sizeof ll);
	}
	exit (1);
}

/* where the case's NaNs are, for the fast-math report */
static void nan_sources (char *out, size_t size)
{
	int i, j;
	out[0] = 0;
	if (isnan (sv.time)) strncat (out, " sv.time", size - strlen (out) - 1);
	if (isnan (sv_ce_scale.value)) strncat (out, " sv_ce_scale", size - strlen (out) - 1);
	if (isnan (sv_ce_max_size.value)) strncat (out, " sv_ce_max_size", size - strlen (out) - 1);
	for (i = 0; i < MAX_CLIENTS; i++)
		for (j = 0; j < 3; j++)
			if (isnan (ents[i].v.origin[j])) {
				strncat (out, " a client origin", size - strlen (out) - 1);
				i = MAX_CLIENTS;
				break;
			}
	for (i = 0; i < MAX_EFFECTS; i++)
		if (isnan (sv.Effects[i].expire_time)) {
			strncat (out, " an expire_time", size - strlen (out) - 1);
			break;
		}
	for (i = 0; i < MAX_EFFECTS; i++) {
		const float *w = (const float *) &sv.Effects[i].ef;
		for (j = 0; j < (int) (sizeof sv.Effects[i].ef / 4); j++)
			if (isnan (w[j]))
				break;
		if (j < (int) (sizeof sv.Effects[i].ef / 4)) {
			strncat (out, " an effect's field", size - strlen (out) - 1);
			break;
		}
	}
	for (i = 0; i < NGLOBALS; i++)
		if (isnan (globals[i])) {
			strncat (out, " a QC parameter", size - strlen (out) - 1);
			break;
		}
}

/* Fold full machine words, then the tail bytes. Length-prefix every field.
 * No pointer values enter the stream. Checkpoint often enough to localise
 * a mismatch without storing several gigabytes of server state. */
static uint64_t hash = UINT64_C(14695981039346656037);
static void mix (uint64_t n)
{
	hash = (hash ^ n) * UINT64_C(1099511628211);
}
static void record (const void *data, size_t len)
{
	const byte *p = data;
	mix (len);
	while (len >= sizeof (uint64_t)) {
		uint64_t word;
		memcpy (&word, p, sizeof word);
		mix (word);
		p += sizeof word;
		len -= sizeof word;
	}
	while (len--)
		mix (*p++);
}

static void checkpoint (const char *group, unsigned seed)
{
	printf ("block %s %u %llu %llu %llu %016llx\n", group, seed, observations,
		fatals, overflow_printed, (unsigned long long) hash);
	hash = UINT64_C(14695981039346656037);
}

static int random_phase;
static void observe (unsigned seed)
{
	int k, c = run_child (PRIMARY);
	kind_count[fx.kind]++;
	observations++;
	if (shared[PRIMARY].violation) {
		fprintf (stderr, "FAIL: #1158 violation %#x in %s seed %u type %d protocol %d\n",
			 shared[PRIMARY].violation, kind_name[fx.kind], seed, fx.directed_type, sv_protocol);
		exit (1);
	}
	mix (seed);
	mix (fx.kind);
	mix (sv_protocol);
	mix (c);
	if (fx.kind == LOAD || fx.kind == STYLES)
		record (text, text_len);
	record (shared[PRIMARY].data, shared[PRIMARY].len);
	if (c) {
		fatals++;
		kind_fatal[fx.kind]++;
		for (k = 0; k < NOUTCOMES; k++)
			if (!strncmp (shared[PRIMARY].first_fatal, outcome[k], strlen (outcome[k])))
				outcome_count[k]++;
	}
	if (fx.kind == PARSE || fx.kind == UPDATE) {
		size_t ll;
		memcpy (&ll, shared[PRIMARY].data + sizeof (int), sizeof ll);
		if (memmem (shared[PRIMARY].data + sizeof (int) + sizeof ll, ll, "CON_Printf", 10))
			overflow_printed++;
	}
	if (!random_phase && !(observations % 128))
		checkpoint ("sweep", seed);
#ifdef GENERATE
	if (fastmath) {
		int bucket = has_nan ? 0 : has_inf ? 2 : 1;
		int f = run_child (FAST_SIDE);
		fast_cases[bucket]++;
		if (f != c || shared[FAST_SIDE].len != shared[PRIMARY].len ||
		    memcmp (shared[FAST_SIDE].data, shared[PRIMARY].data, shared[PRIMARY].len)) {
			fast_differ[bucket]++;
			if (getenv ("HARNESS_FAST_VERBOSE")) {
				char where[256];
				nan_sources (where, sizeof where);
				printf ("  fast-math differs: %s seed %u, NaN in%s\n", kind_name[fx.kind], seed, where);
			}
			if (getenv ("HARNESS_FAST_VERBOSE"))
				printf ("  fast-math differs: %s seed %u, in %s; C %s, fast %s\n", kind_name[fx.kind], seed,
					section (&shared[PRIMARY], first_difference (&shared[FAST_SIDE], &shared[PRIMARY])),
					shared[PRIMARY].first_fatal[0] ? shared[PRIMARY].first_fatal : "returned",
					shared[FAST_SIDE].first_fatal[0] ? shared[FAST_SIDE].first_fatal : "returned");
			if (bucket != 0)
				report ("-ffast-math and IEEE C (a fixture with no NaN)",
					&shared[FAST_SIDE], &shared[PRIMARY], seed);
			/* The one test fast-math reads differently (sv_effect_h2.rs,
			 * THE FLOATS): sv_ce_scale.value > 0 with a NaN scale. */
			if (!isnan (sv_ce_scale.value))
				report ("-ffast-math and IEEE C (a NaN fixture whose sv_ce_scale is a number)",
					&shared[FAST_SIDE], &shared[PRIMARY], seed);
		}
	}
#endif
}

/* ---- the cases ---- */
static void begin (unsigned seed, enum kind kind)
{
	rng = 0x9e3779b97f4a7c15ULL ^ ((uint64_t) seed * 0x100000001b3ULL) ^ ((uint64_t) kind << 40);
	rnd (); rnd ();
	float_mode = (int) (rnd () % 3);
	has_nan = has_inf = 0;
	fx.kind = kind;
	fx.directed_type = -1;
	load_expect = LOAD_ANY;
	load_check = NULL;
	text_len = 0;
	if (text) text[0] = 0;
}

static void random_case (unsigned seed, enum kind kind)
{
	int proto = chance (85) ? (int) (rnd () % NPROTOCOLS) : between (NPROTOCOLS, 9);
	begin (seed, kind);
	fx.sb_choice = chance (55) ? 0 : (int) (rnd () % 3);
	setup_server (proto, fx.sb_choice);
	switch (kind) {
	case PARSE:
		fill_table (chance (5) ? 100 : between (0, 90), 0);
		if (chance (5)) {	/* every slot live, none expired */
			int i;
			for (i = 0; i < MAX_EFFECTS; i++) {
				fill_slot (i, valid_type (), chance (50) ? 0 : 2);
			}
		}
		if (chance (80))
			globals[OFS_PARM0] = (float) valid_type () + (chance (20) ? 0.75f : 0.0f);
		else if (chance (50))
			globals[OFS_PARM0] = (float) between (-5, 300);
		else
			globals[OFS_PARM0] = special ();
		break;
	case UPDATE:
		fill_table (between (0, 60), chance (20) ? 3 : 0);
		break;
	case SAVE:
	case ROUNDTRIP:
		fill_table (between (0, 60), chance (15) ? 3 : 0);
		break;
	case LOAD:
		fill_table (50, 10);	/* what the load must clear */
		effects_text ();
		if (well_formed)
			load_expect = LOAD_MUST_SUCCEED;
		break;
	case STYLES:
		fill_table (30, 10);
		styles_text ();
		break;
	default:
		break;
	}
	phase = kind_name[kind];
	observe (seed);
}

#ifndef GENERATE
/* Exercise the production return boundary before running public adapters. */
static void directed_status (void)
{
	phase = "effect status";
	pr_globals = globals;
	SZ_Init (&other_sb, other_buf, BUFMAX);
	globals[OFS_PARM0] = CE_SM_EXPLOSION;
	CHECK (SvEffect_Parse (&other_sb) == SV_EFFECT_OK);
	CHECK (other_sb.cursize == 9 && globals[OFS_RETURN] == 0);

	/* A bad slot ends the update after its predecessor, before its successor. */
	sv.Effects[1].type = 255;
	sv.Effects[2].type = CE_SM_EXPLOSION;
	other_sb.cursize = 0;
	CHECK (SvEffect_Update (&other_sb) == SV_EFFECT_BAD_SEND);
	CHECK (other_sb.cursize == 9 && other_sb.data[1] == 0);

	/* Exhaustion precedes validation.  With an expired slot the bad parse
	 * clears just that slot and publishes neither an index nor a message. */
	memset (sv.Effects, 0, sizeof sv.Effects);
	for (int i = 0; i < MAX_EFFECTS; ++i)
		sv.Effects[i].type = CE_RAIN;
	globals[OFS_RETURN] = -7;
	globals[OFS_PARM0] = 255;
	CHECK (SvEffect_Parse (&other_sb) == SV_EFFECT_FULL);
	sv.time = sv.Effects[1].expire_time = 2;
	CHECK (SvEffect_Parse (&other_sb) == SV_EFFECT_BAD_PARSE);
	CHECK (!sv.Effects[1].type && globals[OFS_RETURN] == -7 && other_sb.cursize == 9);

	char data[256] = "m\nEffects: 2\nEffect: 7 3 1: 1 2 x\nEffect: 8 3 0: 1 2 3 4\n";
	char style[32768];
	FILE *file = fmemopen (data, strlen (data), "r");
	CHECK (file);
	sv_effect_file_result_t result = SvEffect_LoadLightstyles (file, style);
	CHECK (result.status == SV_EFFECT_EARLY_HEADER && result.index == 1);
	CHECK (!strcmp (sv.lightstyles[0], "m") && !strcmp (style, "Effects:"));
	CHECK (fseek (file, 2, SEEK_SET) == 0);
	result = SvEffect_Load (file);
	CHECK (result.status == SV_EFFECT_MALFORMED && result.index == 7);
	CHECK (sv.Effects[7].ef.Quake.origin[1] == 2 && !sv.Effects[8].type && fgetc (file) == 'x');
	fclose (file);
	sv.Effects[7].type = 999;
	sv.Effects[8].type = CE_SM_EXPLOSION;
	file = fmemopen (data, sizeof data, "w");
	CHECK (file);
	result = SvEffect_Save (file);
	CHECK (result.status == SV_EFFECT_BAD_TYPE && result.index == 7);
	fclose (file);
	CHECK (!strcmp (data, "Effects: 2\nEffect: 7 999 1.000000: "));
}
#endif
/* every type 0..255 through parse, update and save, under every protocol */
static void directed (void)
{
	int type, p, sb;
	unsigned n = 0;
	for (type = 0; type < 256; type++)
		for (p = 0; p < NPROTOCOLS; p++)
			for (sb = 0; sb < 2; sb++) {
				begin (++n, PARSE);
				float_mode = 1;
				fx.sb_choice = sb;
				fx.directed_type = type;
				setup_server (p, sb);
				sv_ce_scale.value = sb == 0 ? 1 : 0;
				sv_ce_max_size.value = 0;
				sv.reliable_datagram.maxsize = BUFMAX;
				sv.reliable_datagram.cursize = 0;
				other_sb.maxsize = BUFMAX;
				other_sb.cursize = 0;
				globals[OFS_PARM0] = (float) type;
				phase = "directed parse";
				observe (n);

				fx.kind = UPDATE;
				memset (sv.Effects, 0, sizeof sv.Effects);
				fill_slot (type % MAX_EFFECTS, type, 0);
				fill_slot ((type + 17) % MAX_EFFECTS, valid_type (), 0);
				phase = "directed update";
				observe (n);

				if (sb == 0) {
					fx.kind = SAVE;
					phase = "directed save";
					observe (n);
					fx.kind = ROUNDTRIP;
					if (type && type <= CE_ONFIRE) {
						phase = "directed roundtrip";
						observe (n);
					}
				}
			}
}

/* A non-empty datagram with exactly enough room, or a byte too little:
 * the last scalar write must overflow on its own, not the whole payload.
 * Exercise both protocol switches and the long H2 bone shard. */
static void directed_wire (void)
{
	static const struct { int type, protocol, js, bytes; } cases[] = {
		{ CE_FOUNTAIN, PROTOCOL_RAVEN_111, 1, 21 },
		{ CE_FOUNTAIN, PROTOCOL_RAVEN_112, 0, 21 },
		{ CE_FOUNTAIN, PROTOCOL_RAVEN_112, 1, 30 },
		{ CE_WHITE_SMOKE, PROTOCOL_RAVEN_111, 0, 25 },
		{ CE_WHITE_SMOKE, PROTOCOL_RAVEN_112, 0, 29 },
		{ CE_BONESHARD, PROTOCOL_RAVEN_112, 0, 45 }
	};
	phase = "directed wire";
	for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
		begin (i, UPDATE);
		float_mode = 1;
		fx.sb_choice = 1;
		fx.directed_type = cases[i].type;
		setup_server (0, fx.sb_choice);
		sv_protocol = cases[i].protocol;
		svs.js_protocol19 = cases[i].js;
		fill_slot (MAX_EFFECTS - 1, cases[i].type, 0);
		other_sb.allowoverflow = true;
		other_sb.overflowed = false;
		other_sb.cursize = 5;
		other_sb.maxsize = other_sb.cursize + cases[i].bytes;
		observe (i);
		other_sb.maxsize--;
		observe (i);
	}
}

/* Clients on and either side of the range of every range-tested type: one
 * effect from sv.reliable_datagram, sixteen active clients along an axis at
 * each candidate range (250, 350, 600, 700) times sv_ce_scale, half a unit
 * in, on it, half and a whole unit out. */
static void directed_ranges (void)
{
	static const float scales[] = { 1, 0.5f, 2, 1.25f };
	static const float ranges[] = { 250, 350, 600, 700 };
	static const float deltas[] = { -0.5f, 0, 0.5f, 1 };
	const vec3_t o = { 100, -50, 30 };
	unsigned n = 0;
	int t, s, i;
	for (t = 0; t < NVALID; t++)
		for (s = 0; s < 4; s++) {
			struct EffectT *e;
			begin (++n, UPDATE);
			float_mode = 1;
			setup_server (1, 0);
			fx.sb_choice = 0;
			fx.directed_type = valid_types[t];
			sv_ce_scale.value = scales[s];
			sv_ce_max_size.value = 0;
			svs.maxclients = MAX_CLIENTS;
			memset (sv.Effects, 0, sizeof sv.Effects);
			fill_slot (7, valid_types[t], 0);
			e = &sv.Effects[7];
			VectorCopy (o, e->ef.Smoke.origin);
			VectorCopy (o, e->ef.Quake.origin);
			VectorCopy (o, e->ef.Teleporter.origin);
			VectorCopy (o, e->ef.Missile.origin);
			VectorCopy (o, e->ef.Chunk.origin);
			for (i = 0; i < MAX_CLIENTS; i++) {
				clients[i].active = 1;
				clients[i].datagram.maxsize = DGMAX;
				clients[i].datagram.cursize = 0;
				VectorCopy (o, ents[i].v.origin);
				ents[i].v.origin[(i + t) % 3] += ranges[i / 4] * scales[s] + deltas[i % 4];
			}
			phase = "directed ranges";
			observe (n);
		}
}

/* Every type from QC parameters that are all one out-of-range value: the
 * float-to-int and float-to-byte conversions of SV_ParseEffect, at NaN, the
 * infinities, 3e9, -3e9, 2^31 and the byte edges. */
static void directed_specials (void)
{
	static const float values[] = {
		NAN, INFINITY, -INFINITY, 3e9f, -3e9f, 2147483648.0f, -2147483648.0f,
		-2147483904.0f, 255.5f, 256.0f, -1.0f, -0.5f, 65536.0f, 1e-40f
	};
	unsigned n = 0;
	int t, v, i;
	for (t = 0; t < NVALID; t++)
		for (v = 0; v < (int) (sizeof values / sizeof values[0]); v++) {
			begin (++n, PARSE);
			float_mode = 1;
			setup_server (1, 1);
			fx.sb_choice = 1;
			fx.directed_type = valid_types[t];
			other_sb.maxsize = BUFMAX;
			other_sb.cursize = 0;
			for (i = OFS_PARM1; i < OFS_PARM7 + 3; i++)
				globals[i] = values[v];
			globals[OFS_PARM0] = (float) valid_types[t];
			has_nan = isnan (values[v]);
			has_inf = isinf (values[v]);
			phase = "directed out-of-range parameters";
			observe (n);
		}
}

/* hand-written savegame text: the stream edges the random damage seldom
 * lands on exactly */
/* #1158: what slot 5 holds after a bone shard then a smoke at index 5,
 * and after a rain then a snow: the second effect's fields alone. */
static int expect_slot (int idx, const struct EffectT *want)
{
	return memcmp (&sv.Effects[idx], want, sizeof *want) != 0;
}
static int repeat_smoke (void)
{
	struct EffectT w;
	memset (&w, 0, sizeof w);
	w.type = CE_WHITE_SMOKE; w.expire_time = 1;
	VectorSet (w.ef.Smoke.origin, 9, 9, 9); VectorSet (w.ef.Smoke.velocity, 9, 9, 9);
	w.ef.Smoke.framelength = 0.5f; w.ef.Smoke.frame = 1.5f;
	return expect_slot (5, &w);
}
static int repeat_snow (void)
{
	struct EffectT w;
	memset (&w, 0, sizeof w);
	w.type = CE_SNOW; w.expire_time = 1;
	VectorSet (w.ef.Rain.min_org, 1, 2, 3); VectorSet (w.ef.Rain.max_org, 4, 5, 6);
	w.ef.Rain.flags = 7; VectorSet (w.ef.Rain.dir, 8, 9, 10); w.ef.Rain.count = 11;
	return expect_slot (5, &w);
}
/* A gravity well saved before the separators (see SV_SaveEffects): it
 * still loads, as it always did, with colour 0 and lifetime 0.5. */
static int legacy_gravity_well (void)
{
	struct EffectT w;
	memset (&w, 0, sizeof w);
	w.type = CE_GRAVITYWELL; w.expire_time = 1;
	VectorSet (w.ef.RD.origin, 1, 2, 10.00000052f); w.ef.RD.lifetime = 0.5f;
	return expect_slot (9, &w);
}

/* #1158: a teleporter body in slot 3 then an earthquake in slot 4.  The
 * old line, origin only, must load as it always did, the next effect
 * after it intact, and the new line must bring velocity and skin. */
static int body_then_quake (float vx, float vy, float vz, float skin)
{
	struct EffectT w;
	memset (&w, 0, sizeof w);
	w.type = CE_TELEPORTERBODY; w.expire_time = 1;
	VectorSet (w.ef.Teleporter.origin, 1, 2, 3);
	VectorSet (w.ef.Teleporter.velocity[0], vx, vy, vz);
	w.ef.Teleporter.skinnum = skin;
	if (expect_slot (3, &w))
		return 1;
	memset (&w, 0, sizeof w);
	w.type = CE_QUAKE;
	VectorSet (w.ef.Quake.origin, 1, 2, 3); w.ef.Quake.radius = 4;
	return expect_slot (4, &w);
}
static int old_body (void)	{ return body_then_quake (0, 0, 0, 0); }
static int new_body (void)	{ return body_then_quake (4, 5, 6, 7); }
static int old_body_at_eof (void)
{
	struct EffectT w;
	memset (&w, 0, sizeof w);
	w.type = CE_TELEPORTERBODY; w.expire_time = 1;
	VectorSet (w.ef.Teleporter.origin, 1, 2, 3);
	return expect_slot (3, &w);
}

/* per fixture: L must load, F must fail, - either */
static const struct { char expect; int (*check) (void); } load_fixture_expect[] = {
	{'F'}, {'L'}, {'F'}, {'F'}, {'F'}, {'F'}, {'F'}, {'F'}, {'F'}, {'-'}, {'F'},
	{'L'}, {'F'}, {'L'}, {'L'}, {'L'}, {'L'}, {'L'}, {'L'},
	{'F'}, {'F'}, {'L'}, {'L'},
	{'L', repeat_smoke}, {'L', repeat_snow}, {'L'}, {'L', legacy_gravity_well}, {'L'}, {'L'},
	{'F'}, {'F'}, {'F'}, {'F'}, {'F'}, {'F'}, {'F'},
	{'L', old_body}, {'L', old_body}, {'L', old_body}, {'L', new_body}, {'L', new_body},
	{'F'}, {'F'}, {'L', old_body_at_eof}, {'L', old_body},
};

static const char *const load_fixtures[] = {
	"",
	"Effects: 0\n",
	"Effects: -1\n",
	"Effects: 257\n",
	"Effects: 256\n",
	"Effects: 256\nEffect: 255 3 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 256 3 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: -1 3 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 3 0 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 3 63 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 3\n",
	/* a 1.11 smoke line at EOF, cut after its length, with \r\n ends */
	"Effects: 1\nEffect: 0 4 0.0: 1 2 3 4 5 6 0.25\n",
	"Effects: 1\nEffect: 0 4 0.0: 1 2 3 4 5 6 0.25",
	"Effects: 1\nEffect: 0 4 0.0: 1 2 3 4 5 6 0.25\r\n\r\n",
	"Effects: 2\nEffect: 0 4 0.0: 1 2 3 4 5 6 0.25\r\n\r\nEffect: 1 3 2.5: 7 8 9 10\n",
	"Effects: 2\nEffect: 0 4 0.0: 1 2 3 4 5 6 0.25\nEffect: 1 46 2.5: 7 8 9 10 11 12 0.05 3\n",
	"Effects: 1\nEffect: 0 62 0.0: 1 2 3 4 5 6 0.05 2.5\nENTITIES\n",
	"Effects: 1\nEffect: 0 62 0.0: 1 2 3 4 5 6 0.05x2.5\n",
	"Effects: 1\nEffect: 0 62 0.0: 1 2 3 4 5 6 nan inf\n",
	/* chunks: the second's %u fails and keeps the first's value */
	"Effects: 2\nEffect: 3 55 0.0: 1 2 3 7 4 5 6 9 Effect: 4 55 0.0: 1 2 3 x 4 5 6 9 ",
	/* the first chunk's %u fails: u is still unassigned */
	"Effects: 1\nEffect: 3 55 0.0: 1 2 3 x 4 5 6 9 ",
	"Effects: 1\nEffect: 3 55 0.0: 1 2 3 4294967295 4 5 6 300 ",
	"Effects: 1\nEffect: 3 55 0.0: 1 2 3 -1 4 5 6 -300 ",
	/* the same slot twice: the second replaces the first entirely */
	"Effects: 2\nEffect: 5 40 3.0: 1 2 3 4 5 6 7 8 9 10 11 12 Effect: 5 4 1.0: 9 9 9 9 9 9 0.5 1.5\n",
	"Effects: 2\nEffect: 5 1 3.0: 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\nEffect: 5 43 1.0: 1 2 3 4 5 6 7 8 9 10 11 ",
	"Effects: 1\nEffect: 9 44 1.0: 1 2 3 5 2.5\n",
	"Effects: 1\nEffect: 9 44 1.0: 1 2 10.00000052.500000\n",
	"Effects: 1\nEffect: 9 2 1.0: 1 2 3 4 5 6 7 8 9 10 11\n",
	"Effects: 1\nEffect: 9 39 1.0: 1 2 3\n",
	/* #1158: short or garbled effects fail the load, file closed */
	"Effects: 1\nEffect: 9 39 1.0: 1 2\n",
	"Effects: 2\nEffect: 3 3 0.0: 1 2 x 4\nEffect: 4 3 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 3 3 x: 1 2 3 4\n",
	"Effects: 1\nEffect: 3 1 0.0: 1 2 3 4 5 6 7 8 9 10 11 12 13 14\n",
	"Effects: 1\nEffect: 3 40 0.0: 1 2 3 4 5 6 7 8 9 10 11 ",
	"Effects: 1\nEffect: 3 55 0.0: 1 2 3 7 4 5\n",
	/* an expire time the scan gives up on partway ("1e"), good fields
	 * after it: only the header's own count fails the effect */
	"Effects: 1\nEffect: 3 3 1e 1 2 3 4\n",
	/* #1158: teleporter bodies, saved by older builds and stock engines
	 * (origin only; LF, CRLF, and a blank line after), then the new line
	 * (LF, CRLF), then the new line cut short and garbled */
	"Effects: 2\nEffect: 3 39 1.0: 1 2 3\nEffect: 4 3 0.0: 1 2 3 4\n",
	"Effects: 2\r\nEffect: 3 39 1.0: 1 2 3\r\nEffect: 4 3 0.0: 1 2 3 4\r\n",
	"Effects: 2\nEffect: 3 39 1.0: 1 2 3\n\n \nEffect: 4 3 0.0: 1 2 3 4\n",
	"Effects: 2\nEffect: 3 39 1.0: 1 2 3 4 5 6 7\nEffect: 4 3 0.0: 1 2 3 4\n",
	"Effects: 2\r\nEffect: 3 39 1.0: 1 2 3 4 5 6 7\r\nEffect: 4 3 0.0: 1 2 3 4\r\n",
	"Effects: 1\nEffect: 3 39 1.0: 1 2 3 4 5\n",
	"Effects: 2\nEffect: 3 39 1.0: 1 2 3 4 5 6 x\nEffect: 4 3 0.0: 1 2 3 4\n",
	"Effects: 1\nEffect: 3 39 1.0: 1 2 3",	/* the old "%f\n" took EOF */
	"Effects: 2\nEffect: 3 39 1.0: 1 2 3 \t\nEffect: 4 3 0.0: 1 2 3 4\n",	/* and blanks */
};
#define NLOADFIX	((int) (sizeof load_fixtures / sizeof load_fixtures[0]))

static void directed_loads (void)
{
	int i, k, styles;
	char tok[16];
	CHECK (sizeof load_fixture_expect / sizeof load_fixture_expect[0] == (size_t) NLOADFIX);
	for (i = 0; i < NLOADFIX; i++)
		for (styles = 0; styles < 3; styles++) {
			begin ((unsigned) i + 1, styles ? STYLES : LOAD);
			/* 64 styles is the jsHexen2 layout, refused before the effects */
			if (styles != 2) {
				load_expect = load_fixture_expect[i].expect == 'L' ? LOAD_MUST_SUCCEED :
					load_fixture_expect[i].expect == 'F' ? LOAD_MUST_FAIL : LOAD_ANY;
				load_check = load_fixture_expect[i].check;
			}
			float_mode = 1;
			setup_server (1, 0);
			fill_table (50, 10);
			if (styles == 1)
				for (k = 0; k < MAX_LIGHTSTYLES; k++) {
					snprintf (tok, sizeof tok, "s%d%s", k, k & 1 ? "\n" : " ");
					text_str (tok);
				}
			else if (styles == 2)
				for (k = 0; k < 64; k++)
					text_str ("m\n");
			text_str (load_fixtures[i]);
			phase = styles ? "directed styles" : "directed load";
			observe ((unsigned) i + 1);
		}
}

static int saved_slots (void)
{
	return memcmp (sv.Effects, before_save, sizeof before_save);
}

/* Sparse slots, including an expired effect and the last slot. The chunk
 * has no newline, a skin alone needs the full body tail, and only 1.11
 * omits a zero smoke frame. All these values round-trip exactly. */
static void directed_persistence (void)
{
	const struct shared *c = &shared[PRIMARY];
	for (int old = 0; old <= 1; old++) {
		begin (old, ROUNDTRIP);
		float_mode = 1;
		setup_server (0, 0);
		sv_protocol = old ? PROTOCOL_RAVEN_111 : PROTOCOL_RAVEN_112;
		sv.time = 50;
		sv.Effects[0].type = CE_WHITE_SMOKE;
		sv.Effects[0].expire_time = 5;
		sv.Effects[0].ef.Smoke.framelength = 0.25f;
		sv.Effects[2].type = CE_CHUNK;
		sv.Effects[2].ef.Chunk.type = 129;
		VectorSet (sv.Effects[2].ef.Chunk.srcVel, 1, -2, 3);
		sv.Effects[2].ef.Chunk.numChunks = 255;
		sv.Effects[3].type = CE_GRAVITYWELL;
		sv.Effects[3].ef.RD.origin[2] = 10;
		sv.Effects[3].ef.RD.color = 5;
		sv.Effects[3].ef.RD.lifetime = 2.5f;
		sv.Effects[MAX_EFFECTS - 1].type = CE_TELEPORTERBODY;
		sv.Effects[MAX_EFFECTS - 1].ef.Teleporter.skinnum = 7;
		text_str ("Effects: 4\n"
			  "Effect: 0 4 5.000000: 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.250000");
		text_str (old ? "\n" : " 0.000000\n");
		text_str ("Effect: 2 55 0.000000: 0.000000 0.000000 0.000000 129 1.000000 -2.000000 3.000000 255 "
			  "Effect: 3 44 0.000000: 0.000000 0.000000 10.000000 5 2.500000\n"
			  "Effect: 255 39 0.000000: 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 7.000000\n");
		load_expect = LOAD_MUST_SUCCEED;
		load_check = saved_slots;
		phase = "sparse roundtrip";
		observe (old);
		CHECK (c->position == (long) text_len && c->len - c->stream_at == text_len);
		CHECK (!memcmp (c->data + c->stream_at, text, text_len));
	}
}

/* Split at the exact point the next reader sees, even on a fatal load.
 * observe() also covers every byte of the partially populated slots. */
static void directed_streams (void)
{
	static const struct { const char *consumed, *rest, *error; } cases[] = {
		{ "Effects: ", "x\n", "missing or invalid effect count" },
		{ "Effects: 1\nEffect: ", "x 3 1: 2", "bad index" },
		{ "Effects: 1\nEffect: 17 999 ", "x: 2", "bad type" },
		/* Both conversions succeed even when the colon doesn't match. */
		{ "Effects: 1\nEffect: 17 3 1 2 3 4 5\n", "ENTITIES", NULL },
		/* A 1.11 smoke skips CR/LF only. A blank instead starts a frame. */
		{ "Effects: 1\nEffect: 17 4 1: 1 2 3 4 5 6 .5\r\n\n", "\t ENTITIES", NULL },
		{ "Effects: 1\nEffect: 17 4 1: 1 2 3 4 5 6 .5 \t\r\n", "ENTITIES", "truncated or malformed effect 17" },
		/* A failed integer scan leaves .25 for the rain wait. */
		{ "Effects: 1\nEffect: 17 1 1: 1 2 3 4 5 6 7 8 9 10 11 12 13 .25\n",
		  "ENTITIES", "truncated or malformed effect 17" },
		/* The bad second header clears the repeated slot, still reads
		 * the quake fields and fails before the next record. */
		{ "Effects: 3\nEffect: 17 39 1: 1 2 3 4 5 6 7\nEffect: 17 3 - 8 9 10 11\n",
		  "Effect: 18 3 0: 1 2 3 4\n", "truncated or malformed effect 17" },
		/* Only the colour may fail on a gravity well. A failed final
		 * chunk count reuses the last successful unsigned scan. */
		{ "Effects: 1\nEffect: 17 44 1: 1 2 3 4 ", "x\n", "truncated or malformed effect 17" },
		{ "Effects: 1\nEffect: 17 55 1: 1 2 3 267 4 5 6 ", "x\n", "truncated or malformed effect 17" },
	};
	const struct shared *c = &shared[PRIMARY];
	for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		begin (i, LOAD);
		float_mode = 1;
		setup_server (0, 0);
		memset (sv.Effects, 0x5a, sizeof sv.Effects);
		text_str (cases[i].consumed);
		text_str (cases[i].rest);
		load_expect = cases[i].error ? LOAD_MUST_FAIL : LOAD_MUST_SUCCEED;
		phase = "directed stream boundary";
		observe (i);
		CHECK (c->position == (long) strlen (cases[i].consumed));
		if (cases[i].error) {
			char message[160];
			snprintf (message, sizeof message, "Host_Error: SV_LoadEffects: %s", cases[i].error);
			CHECK (!strcmp (c->first_fatal, message));
		} else {
			CHECK (c->len - c->stream_at == strlen (cases[i].rest));
			CHECK (!memcmp (c->data + c->stream_at, cases[i].rest, strlen (cases[i].rest)));
		}
	}
}

/* ---- CPU ---- */
static double bench (enum side side)
{
	void (*parse) (sizebuf_t *) = ENTRY(SV_ParseEffect);
	void (*update) (sizebuf_t *) = ENTRY(SV_UpdateEffects);
	static byte big[1 << 16];
	clock_t start;
	int round, t, i;

	begin (1, PARSE);
	float_mode = 1;
	setup_server (1, 0);
	for (i = 0; i < MAX_CLIENTS; i++) {
		clients[i].active = 1;
		clients[i].datagram.maxsize = DGMAX;
		clients[i].datagram.allowoverflow = 1;
	}
	svs.maxclients = MAX_CLIENTS;
	sv_ce_scale.value = 1;
	sv_ce_max_size.value = 0;
	sv.reliable_datagram.data = big;
	sv.reliable_datagram.maxsize = sizeof big;
	start = clock ();
	for (round = 0; round < 3000; round++) {
		memset (sv.Effects, 0, sizeof sv.Effects);
		for (t = 0; t < NVALID; t++) {
			sv.reliable_datagram.cursize = 0;
			for (i = 0; i < MAX_CLIENTS; i++)
				clients[i].datagram.cursize = 0;
			globals[OFS_PARM0] = (float) valid_types[t];
			parse (&sv.reliable_datagram);
		}
		for (i = 0; i < 4; i++) {
			other_sb.data = big;
			other_sb.maxsize = sizeof big;
			other_sb.cursize = 0;
			update (&other_sb);
		}
	}
	return (double) (clock () - start) / CLOCKS_PER_SEC;
}

#ifndef GENERATE
/* Probe the Rust return boundary without fatal error translation. */
static void slot_probes (void)
{
	const float expiry[] = {0, -0.0f, NAN, INFINITY, -INFINITY, 1.999f, 2, 2.001f};
	pr_globals = globals;
	globals[OFS_PARM0] = CE_SM_EXPLOSION;
	sv.time = 2;
	for (int i = 0; i < MAX_EFFECTS; ++i) {
		for (unsigned k = 0; k < sizeof expiry / sizeof *expiry; ++k) {
			for (int j = 0; j < MAX_EFFECTS; ++j) {
				sv.Effects[j].type = CE_RAIN;
				sv.Effects[j].expire_time = 0;
			}
			sv.Effects[i].expire_time = expiry[k];
			if (i + 1 < MAX_EFFECTS)
				sv.Effects[i + 1].type = 0;
			SZ_Init (&other_sb, other_buf, BUFMAX);
			globals[OFS_RETURN] = -1;
			int status = SvEffect_Parse (&other_sb);
			CHECK (status == SV_EFFECT_OK || status == SV_EFFECT_FULL);
			printf ("%d %u %d %d %d\n", i, k, status == SV_EFFECT_OK,
				(int) globals[OFS_RETURN], other_sb.cursize);
		}
	}
}
#endif

int main (int argc, char **argv)
{
	unsigned seed, cases = argc > 1 ? (unsigned) atoi (argv[1]) : 3000;
	int k;
#ifdef GENERATE
	if (getenv ("HARNESS_FASTMATH") && !strcmp (getenv ("HARNESS_FASTMATH"), "0"))
		fastmath = 0;
#else
	phase = "facts layout";
	CHECK (SvEffectH2_TargetFactsSize () == SvEffectH2_RustFactsSize ());
	if (argc == 2 && !strcmp (argv[1], "--slots")) {
		slot_probes ();
		return 0;
	}
	directed_status ();
#endif
	shared = mmap (NULL, 2 * sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK (shared != MAP_FAILED);
	directed ();
	directed_wire ();
	directed_loads ();
	directed_persistence ();
	directed_streams ();
	directed_ranges ();
	directed_specials ();
	checkpoint ("directed", 0);
	random_phase = 1;
	for (seed = 1; seed <= cases; seed++) {
		for (k = 0; k < NKINDS; k++)
			random_case (seed, (enum kind) k);
		if (!(seed % 50) || seed == cases)
			checkpoint ("random", seed);
	}
	printf ("%llu observations in %llu children (%llu fatal), %llu overflows\n",
		observations, children, fatals, overflow_printed);
	for (k = 0; k < NKINDS; k++)
		printf ("  %-10s %6llu cases, %5llu fatal\n", kind_name[k], kind_count[k], kind_fatal[k]);
	for (k = 0; k < NOUTCOMES; k++)
		printf ("  outcome \"%s\": %llu\n", outcome[k], outcome_count[k]);
#ifdef GENERATE
	if (fastmath)
		printf ("  -ffast-math C differs from IEEE C in %llu of %llu NaN-fixture cases, "
			"%llu of %llu finite, %llu of %llu infinity-without-NaN\n",
			fast_differ[0], fast_cases[0], fast_differ[1], fast_cases[1],
			fast_differ[2], fast_cases[2]);
#endif

	phase = "floors";
	for (k = 0; k < NOUTCOMES; k++)
		CHECK (outcome_count[k] >= 1);
	CHECK (overflow_printed >= 1);

	if (getenv ("HARNESS_SKIP_BENCH")) {
		printf ("RESULT: PASS (bench skipped)\n");
		return 0;
	}
	phase = "CPU budget";
	double seconds = bench (PRIMARY) + bench (PRIMARY);
	CHECK (seconds > 0);
	printf ("seconds %.9f\n", seconds);
#ifdef GENERATE
	printf ("fast-math %.9f\n", bench (FAST_SIDE) + bench (FAST_SIDE));
#endif
	printf ("RESULT: PASS\n");
	return 0;
}
