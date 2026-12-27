/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * One hwsv scenario driver, built twice with disjoint effect implementations.
 * GENERATE records IEEE original.c and audits the engine's -ffast-math C
 * against it (only NaN fixtures may differ). The replay build links only
 * the release Rust effects and their production target adapter. Each child
 * reports all calls, slots, clients, globals, save bytes and unread suffix,
 * including the state at a fatal exit.
 *
 * Recipients are real.  SV_Multicast is the frozen C of sv_multicast_hw
 * (#1135), and the PVS and PHS rows it reads are built per seed by the frozen
 * SV_CalcPHS of sv_spawn_hw (#1136) from a random 65-leaf visibility, as the
 * sv_multicast_hw harness builds its #1147 fixture.  The leaf of a point is a
 * hash of its bits, so the effect origins and the edict origins all pick
 * leaves, and the delivered bytes show which clients each effect reached.
 *
 * #1156 changed the Rust and the frozen C together. In addition to the
 * records, each implementation is held to those fixes on its own:
 * directed() checks hand-computed results, and every random case checks the
 * invariants in check_1156().
 */
#define _GNU_SOURCE
#include "quakedef.h"
#include "../../sv_effect_target.h"
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void SV_ParseMultiEffect (sizebuf_t *sb);
float SV_GetMultiEffectId (void);
void SV_setseed (int seed);
float SV_seedrand (void);
#ifdef GENERATE
#define EFFECT_FUNCTIONS(X) X(SV_SendEffect) X(SV_ParseEffect) X(SV_ParseMultiEffect) \
	X(SV_GetMultiEffectId) X(SV_setseed) X(SV_seedrand) X(SV_SaveEffects) X(SV_LoadEffects)
#define ORIGINAL(f) extern __typeof__(f) c_##f;
#define FASTMATH(f) extern __typeof__(f) f_##f;
EFFECT_FUNCTIONS(ORIGINAL)
EFFECT_FUNCTIONS(FASTMATH)
#define CALL(f, ...) (side == 2 ? f_##f : c_##f)(__VA_ARGS__)
enum { PRIMARY = 0, SIDES = 2 };
#else
#define CALL(f, ...) f(__VA_ARGS__)
enum { PRIMARY = 1, SIDES = 1 };
#endif

/* The server's globals, then the frozen C the fixture is built from: the
 * PHS rows (sv_spawn_hw's SV_CalcPHS) and the delivery (sv_multicast_hw's
 * SV_Multicast), both under c_ names so SV_Multicast is free for the
 * recorder below. */
#include "sv_init.c"
#define SV_ModelIndex c_SV_ModelIndex
#define SV_FlushSignon c_SV_FlushSignon
#define SV_CreateBaseline c_SV_CreateBaseline
#define SV_GetLevelname c_SV_GetLevelname
#define SV_SaveSpawnparms c_SV_SaveSpawnparms
#define SV_CalcPHS c_SV_CalcPHS
#define SV_SpawnServer c_SV_SpawnServer
#include "../../sv_spawn_hw/tests/original.c"
#define SV_Multicast c_SV_Multicast
#define SV_MulticastSpecific c_SV_MulticastSpecific
#define SV_StopSound c_SV_StopSound
#define SV_UpdateSoundPos c_SV_UpdateSoundPos
#define SV_StartSound c_SV_StartSound
#define SV_StartParticle c_SV_StartParticle
#define SV_StartParticle2 c_SV_StartParticle2
#define SV_StartParticle3 c_SV_StartParticle3
#define SV_StartParticle4 c_SV_StartParticle4
#define SV_StartRainEffect c_SV_StartRainEffect
#include "../../sv_multicast_hw/tests/original.c"
#undef SV_Multicast

cvar_t sv_phs, sv_ce_scale, sv_ce_max_size;
unsigned int clients_multicast;
sizebuf_t net_message;
float *pr_globals;
int pr_edict_size;

static float globals[64];
#define ESIZE ((int)((sizeof (edict_t) + 15) & ~15))
static byte arena[MAX_EDICTS * ESIZE] __attribute__((aligned(16)));
#define EDICT(n) ((edict_t *)(arena + (size_t)(n) * ESIZE))

enum { ROWS = 65, WIDTH = ((ROWS + 31) >> 5) * 4 };
static qmodel_t world;
static mleaf_t leaves[ROWS + 1];
static _Alignas(unsigned int) byte pvs_rows[(ROWS + 1) * WIDTH], phs_rows[(ROWS + 1) * WIDTH];
static byte leaf_pvs[ROWS + 1][(ROWS + 7) / 8];

/* ------------------------------------------------------------------------ */
/* What one run leaves behind.                                               */

#define LOGMAX (1 << 18)
#define FILEMAX (1 << 16)
struct client_out {
	sizebuf_t message, datagram;
	byte message_buf[HWNET_MAX_MSGLEN], datagram_buf[MAX_DATAGRAM];
};
struct observation {
	int status, loglen, filelen, restlen, closed;
	unsigned drew;		/* 1 a NaN, 2 an infinity in the fixture */
	unsigned nan_in;	/* 1 sv.time, 2 sv_ce_scale, 4 a live slot's expire_time */
	uint64_t cover;
	unsigned mask;
	unsigned violation;	/* #1156 invariants a run broke, see check_1156() */
	int bad_slot;		/* the slot a bad starteffect type would claim, or -1 */
	float return_before;	/* OFS_RETURN before that starteffect */
	unsigned char types[4][256];	/* per function: effect types reached */
	sizebuf_t multicast, reliable;
	byte multicast_buf[MAX_MSGLEN], reliable_buf[MAX_MSGLEN];
	struct EffectT effects[MAX_EFFECTS];
	float globals[64];
	struct client_out clients[MAX_CLIENTS];
	byte file[FILEMAX], rest[FILEMAX];
	byte log[LOGMAX];
};
static struct observation *obs;
static int logging = 1;
static const char *phase = "setup";
static uint64_t seed;

#define CHECK(condition) do { if (!(condition)) { \
	fprintf(stderr, "%s:%d: %s (seed %llu): %s\n", __FILE__, __LINE__, phase, \
	        (unsigned long long)seed, #condition); exit(1); \
} } while (0)

enum { L_PRINT = 1, L_MULTICAST, L_DELIVERED, L_NUM, L_RUNERROR, L_ERROR, L_SYSERROR, L_FCLOSE,
       L_RETURN, L_CALL, L_EDICT_NUM };
/* Paths a run reached; the parent requires each to be reached many times. */
enum { C_PVS, C_ALL, C_TO_BUFFER, C_BUBBLE_RANGE, C_BUBBLE_SENT, C_FULL, C_EXPIRED_REUSE,
       C_RUN_ERROR, C_SV_ERROR, C_BAD_PARSE, C_BAD_SEND, C_BAD_SAVE, C_BAD_LOAD, C_MULTI,
       C_MULTI_BAD, C_MULTI_FULL, C_SAME_SLOT, C_SEED, C_IDS, C_SAVE, C_LOAD_OK,
       C_LOAD_TOTAL, C_LOAD_INDEX, C_LOAD_FAILED, C_TURNED, C_BOLTS3,
       C_NUM_BAD, C_SCALE_OFF, C_DELIVERED_SOME, C_DELIVERED_NONE, C_FLOOR3_DROPPED, C_COUNT };
static const char *cover_names[C_COUNT] = {
	"PVS multicast", "multicast to all", "written to a buffer", "bubble owner out of range",
	"bubble sent", "MAX_EFFECTS reached", "expired slot reused", "PR_RunError", "SV_Error",
	"bad starteffect type", "bad send type", "bad save type", "bad load type", "multieffect",
	"bad multieffect type", "multieffect full", "sv.time + 10 rounds to sv.time", "seedrand",
	"multieffect ids", "save", "load succeeded", "load: bad count", "load: bad index",
	"load: a read failed", "turned bolts",
	"three bolts", "NUM_FOR_EDICT bad pointer", "sv_ce_scale off", "delivered to some",
	"delivered to none", "CE_FLOOR_EXPLOSION3 dropped"
};
static int coverage[C_COUNT];
static int type_floor[4][256];
#define COVER(c) (obs ? (void)(obs->cover |= 1ull << (c)) : (void)0)

static void logw(const void *p, int n)
{
	if (!logging || !obs)
		return;
	CHECK(obs->loglen + n <= LOGMAX);
	memcpy(obs->log + obs->loglen, p, n);
	obs->loglen += n;
}
static void logi(int v) { logw(&v, sizeof v); }
static void logs(const char *s) { logw(s, (int)strlen(s) + 1); }

/* The save file: a cookie stream, so the bytes written, the bytes left
 * unread and the close are all seen. */
static FILE *save_file;
static const char *load_text;
static int load_len, load_pos;

static ssize_t file_write(void *cookie, const char *buf, size_t size)
{
	(void)cookie;
	if (obs) {
		CHECK(obs->filelen + (int)size <= FILEMAX);
		memcpy(obs->file + obs->filelen, buf, size);
		obs->filelen += (int)size;
	}
	return (ssize_t)size;
}
static ssize_t file_read(void *cookie, char *buf, size_t size)
{
	(void)cookie;
	size_t n = (size_t)(load_len - load_pos) < size ? (size_t)(load_len - load_pos) : size;
	/* Short reads, so where a failed scan stops shows in what is left. */
	if (n > 7)
		n = 7;
	memcpy(buf, load_text + load_pos, n);
	load_pos += (int)n;
	return (ssize_t)n;
}
static int file_close(void *cookie)
{
	(void)cookie;
	logi(L_FCLOSE);
	if (obs)
		obs->closed = 1;
	save_file = NULL;
	return 0;
}
static FILE *open_file(int reading)
{
	cookie_io_functions_t io = { .read = file_read, .write = file_write, .close = file_close };
	FILE *f = fopencookie(NULL, reading ? "r" : "w", io);
	CHECK(f != NULL);
	return f;
}

/* The cookie's read offset includes stdio read-ahead. Drain the logical
 * remainder, including any pushed-back byte, before a fatal fclose too. */
static void capture_rest(void)
{
	obs->restlen = (int)fread(obs->rest, 1, sizeof obs->rest, save_file);
	CHECK(!ferror(save_file));
}

int fclose(FILE *file)
{
	static int (*real)(FILE *);
	if (!real)
		real = (int (*)(FILE *))dlsym(RTLD_NEXT, "fclose");
	if (file == save_file && load_text)
		capture_rest();
	return real(file);
}

#ifdef HARNESS_GCOV
extern void __gcov_dump(void);
#endif
__attribute__((noreturn)) static void leave(int code)
{
#ifdef HARNESS_GCOV
	__gcov_dump();
#endif
	_exit(code);
}

static void capture(int status)
{
	if (!obs)
		return;
	obs->status = status;
	obs->mask = clients_multicast;
	obs->multicast = sv.multicast;
	obs->reliable = sv.reliable_datagram;
	memcpy(obs->multicast_buf, sv.multicast_buf, sizeof obs->multicast_buf);
	memcpy(obs->reliable_buf, sv.reliable_datagram_buf, sizeof obs->reliable_buf);
	memcpy(obs->effects, sv.Effects, sizeof obs->effects);
	memcpy(obs->globals, globals, sizeof obs->globals);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		struct client_out *o = &obs->clients[i];
		o->message = cl->netchan.message;
		o->datagram = cl->datagram;
		memcpy(o->message_buf, cl->netchan.message_buf, sizeof o->message_buf);
		memcpy(o->datagram_buf, cl->datagram_buf, sizeof o->datagram_buf);
	}
	if (save_file) {
		int was = logging;
		logging = 0;	/* the harness's own reads are not the run's calls */
		if (load_text)
			capture_rest();
		else
			fflush(save_file);
		logging = was;
	}
}

/* ------------------------------------------------------------------------ */
/* The engine around the encoder.                                          */

/* #1156: developer lines naming a dropped CE_FLOOR_EXPLOSION3, counted even
 * where nothing is logged (directed()). */
static int floor3_prints;

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	char text[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(text, sizeof text, fmt, args);
	va_end(args);
	if (flags == _PRINT_DEVEL && strstr(text, "SV_ParseEffect: CE_FLOOR_EXPLOSION3"))
		++floor3_prints;
	logi(L_PRINT); logi(flags); logs(text);
}

/* The error paths, told apart by their messages. */
static void classify(const char *text)
{
	if (strstr(text, "bad numeffects")) COVER(C_LOAD_TOTAL);
	if (strstr(text, "bad index")) COVER(C_LOAD_INDEX);
	if (strstr(text, "Error while loading")) COVER(C_LOAD_FAILED);
	if (strstr(text, "LoadEffects: bad type")) COVER(C_BAD_LOAD);
}

#define FATAL(fn, kind, cover) void fn(const char *fmt, ...) { \
	char text[1024]; va_list args; va_start(args, fmt); \
	vsnprintf(text, sizeof text, fmt, args); va_end(args); \
	if (!obs) fprintf(stderr, "%s: %s (%s, seed %llu)\n", #fn, text, phase, (unsigned long long)seed); \
	COVER(cover); classify(text); logi(kind); logs(text); capture(100 + kind); leave(100 + kind); \
}
FATAL(PR_RunError, L_RUNERROR, C_RUN_ERROR)
FATAL(SV_Error, L_ERROR, C_SV_ERROR)
FATAL(Sys_Error, L_SYSERROR, C_SV_ERROR)

void *Hunk_AllocName(int size, const char *name)
{
	CHECK(size == sizeof pvs_rows);
	return memset(!strcmp(name, "pvs") ? pvs_rows : phs_rows, 0, size);
}

byte *Mod_LeafPVS(mleaf_t *leaf, qmodel_t *model)
{
	int number = leaf - leaves;
	CHECK(model == &world && number >= 0 && number <= ROWS);
	return leaf_pvs[number];
}

/* A point's leaf is a hash of its bits: NULL now and then, solid leaf 0
 * sometimes, and every leaf up to the last. */
mleaf_t *Mod_PointInLeaf(vec3_t point, qmodel_t *model)
{
	uint32_t h = 2166136261u;
	const byte *b = (const byte *)point;
	CHECK(model == &world);
	for (int i = 0; i < 12; ++i)
		h = (h ^ b[i]) * 16777619u;
	h ^= h >> 13;
	if (h % 23 == 0)
		return NULL;
	return &leaves[(h >> 5) % (ROWS + 1)];
}

/* As pr_edict.c's: a pointer outside the edicts is reported and is 0. */
int NUM_FOR_EDICT(edict_t *e)
{
	int b = (int)((byte *)e - (byte *)sv.edicts);
	b = b / pr_edict_size;
	logi(L_NUM); logi(b);
	if (b < 0 || b >= sv.num_edicts) {
		COVER(C_NUM_BAD);
		CON_Printf(_PRINT_DEVEL, "%s: bad pointer, Index %d, Total %d\n", "NUM_FOR_EDICT", b, sv.num_edicts);
		return 0;
	}
	return b;
}

/* As pr_edict.c's: a number outside the edicts is a Host_Error. */
edict_t *EDICT_NUM(int n)
{
	logi(L_EDICT_NUM); logi(n);
	if (n < 0 || n >= sv.num_edicts)
		SV_Error("%s: bad number %i", "EDICT_NUM", n);
	return EDICT(n);
}

/* Record the encoder's request, then deliver it for real. */
void SV_Multicast(vec3_t origin, int to)
{
	logi(L_MULTICAST); logw(origin, sizeof (vec3_t)); logi(to);
	logi(sv.multicast.cursize);
	if (sv.multicast.cursize > 0 && sv.multicast.cursize <= sv.multicast.maxsize)
		logw(sv.multicast.data, sv.multicast.cursize);
	COVER(to == MULTICAST_PVS_R ? C_PVS : C_ALL);
	c_SV_Multicast(origin, to);
	logi(L_DELIVERED); logi((int)clients_multicast);
	COVER(clients_multicast ? C_DELIVERED_SOME : C_DELIVERED_NONE);
}

/* ------------------------------------------------------------------------ */
/* Fixtures                                                                  */

static uint64_t rng;
static uint64_t next(void)
{
	uint64_t z = (rng += 0x9e3779b97f4a7c15ull);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	return z ^ (z >> 31);
}
static int below(int n) { return (int)(next() % (uint64_t)n); }
static int chance(int percent) { return below(100) < percent; }
/* 0: any value, 1: finite values only, 2: no NaN (infinities allowed).
 * Every list below starts with a finite value, which stands in. */
static int finite_mode;
static float pick(const float *v, int n)
{
	float f = v[below(n)];
	if ((finite_mode == 1 && !isfinite(f)) || (finite_mode == 2 && isnan(f)))
		f = v[0];
	if (obs)
		obs->drew |= isnan(f) ? 1 : isinf(f) ? 2 : 0;
	return f;
}
#define PICK(...) ({ static const float v_[] = {__VA_ARGS__}; pick(v_, sizeof v_ / sizeof v_[0]); })
#define DPICK(...) ({ const float v_[] = {__VA_ARGS__}; pick(v_, sizeof v_ / sizeof v_[0]); })
static float frand(float lo, float hi) { return lo + (hi - lo) * (float)(next() % 100001) / 100000.0f; }

/* Any float a QuakeC vector component or a slot field might hold. */
static float value(void)
{
	if (chance(55))
		return frand(-4096, 4096);
	return PICK(0, -0.0f, 0.5f, -1, 127.5f, 255.9f, 256, -129, 32767.5f, 65536, 1e6f, -2.5e7f,
	            NAN, -NAN, INFINITY, -INFINITY, 3e9f, -3e9f, 2147483648.0f, 1e-40f, 3.4e38f);
}
/* Something that converts to an int: small mostly, out of range sometimes. */
static float int_value(void)
{
	if (chance(60))
		return (float)(below(600) - 100) + (chance(20) ? 0.75f : 0);
	return value();
}

/* The effect types: every one effects.h defines, CE_NONE, and past them. */
#define MAXTYPE 76
static int any_type(void)
{
	static const int odd[] = {0, CE_FLOOR_EXPLOSION3, 75, 255, 300};
	if (chance(4))
		return odd[below(5)];
	return 1 + below(74);
}

static void vec(float *v)
{
	for (int k = 0; k < 3; ++k)
		v[k] = value();
}

/* A slot of the given type with every word set, then the ints of its own
 * union member set as ints. */
static void fill_slot(int idx, int type)
{
	struct EffectT *e = &sv.Effects[idx];
	float *w = (float *)e;
	for (size_t i = 0; i < sizeof *e / sizeof (float); ++i)
		w[i] = value();
	e->type = type;
	e->expire_time = chance(30) ? 0 : (float)(sv.time + PICK(1, -0.25f, 10, 0, -50, 1e9f, NAN, INFINITY));
	e->client_list = (unsigned)next();
	switch (type) {
	case CE_RAIN:
		e->ef.Rain.color = below(70000) - 2000;
		e->ef.Rain.count = chance(90) ? below(400) : (int)next();
		break;
	case CE_FOUNTAIN:
		e->ef.Fountain.color = below(70000) - 2000;
		e->ef.Fountain.cnt = below(600) - 100;
		break;
	case CE_SCARABCHAIN:
		e->ef.Chain.owner = chance(80) ? below(sv.num_edicts) : (int)next();
		e->ef.Chain.material = chance(80) ? below(30) : (int)next();
		e->ef.Chain.tag = below(600) - 100;
		e->ef.Chain.state = below(3);
		break;
	case CE_DEATHBUBBLES:
		e->ef.Bubble.owner = chance(80) ? below(sv.num_edicts) : (int[]){sv.num_edicts, -1, (int)next()}[below(3)];
		e->ef.Bubble.count = below(600) - 100;
		break;
	case CE_HWSHEEPINATOR: case CE_HWXBOWSHOOT:
		e->ef.Xbow.turnedbolts = chance(40) ? 0 : chance(80) ? below(32) : (int)next();
		e->ef.Xbow.activebolts = chance(50) ? 31 : (int)next();
		e->ef.Xbow.bolts = below(8);
		e->ef.Xbow.randseed = (int)next();
		if (e->ef.Xbow.turnedbolts & 31) COVER(C_TURNED);
		break;
	}
}

static void edicts(void)
{
	pr_edict_size = ESIZE;
	sv.edicts = EDICT(0);
	sv.num_edicts = chance(5) ? MAX_EDICTS : MAX_CLIENTS + 1 + below(100);
	for (int n = 0; n < sv.num_edicts; ++n)
		vec(EDICT(n)->v.origin);
}

static void clients(void)
{
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		static const int states[] = {cs_free, cs_zombie, cs_connected, cs_spawned, cs_spawned, cs_spawned};
		cl->state = states[below(6)];
		cl->edict = EDICT(i + 1);
		cl->spectator = chance(10);
		SZ_Init(&cl->netchan.message, cl->netchan.message_buf, chance(5) ? 40 : HWNET_MAX_MSGLEN);
		cl->netchan.message.allowoverflow = true;
		cl->netchan.message.cursize = below(30);
		SZ_Init(&cl->datagram, cl->datagram_buf, MAX_DATAGRAM);
		cl->datagram.allowoverflow = true;
		cl->datagram.cursize = below(30);
		for (int k = 0; k < cl->netchan.message.cursize; ++k)
			cl->netchan.message_buf[k] = (byte)next();
		for (int k = 0; k < cl->datagram.cursize; ++k)
			cl->datagram_buf[k] = (byte)next();
	}
}

/* A random visibility over ROWS leaves, made into PVS and PHS rows by the
 * frozen SV_CalcPHS (logging off: its prints are the fixture's). */
static void visibility(void)
{
	world.leafs = leaves;
	world.numleafs = ROWS;
	sv.worldmodel = &world;
	memset(leaf_pvs[0], 255, sizeof leaf_pvs[0]);
	int density = 2 + below(60);
	for (int n = 1; n <= ROWS; ++n) {
		for (int j = 0; j < (int)sizeof leaf_pvs[n]; ++j) {
			byte bits = 0;
			for (int k = 0; k < 8; ++k)
				bits |= (byte)(below(100) < density) << k;
			leaf_pvs[n][j] = bits;
		}
		leaf_pvs[n][(n - 1) >> 3] |= 1 << ((n - 1) & 7);
	}
	int was = logging;
	logging = 0;
	c_SV_CalcPHS();
	logging = was;
}

static void globals_random(void)
{
	for (int i = 0; i < 64; ++i)
		globals[i] = value();
	pr_globals = globals;
}

/* G_INT of an edict reference: a byte offset into the edicts. */
static int edict_ref(void)
{
	if (chance(85))
		return below(sv.num_edicts) * ESIZE + (chance(10) ? below(ESIZE) : 0);
	return chance(50) ? sv.num_edicts * ESIZE + below(3) * ESIZE : -ESIZE * (1 + below(4));
}

/* starteffect's parameters for a type, the way the gamecode passes them. */
static void start_parms(int type)
{
	globals_random();
	globals[OFS_PARM0] = chance(90) ? (float)type : DPICK((float)type + 0.75f, (float)type + 256,
	                                                     (float)type - 256, NAN, INFINITY, -1, 3e9f, 2147483648.0f);
	switch (type) {
	case CE_DEATHBUBBLES:
		((int *)globals)[OFS_PARM1] = edict_ref();
		break;
	case CE_SCARABCHAIN:
		((int *)globals)[OFS_PARM2] = edict_ref();
		if (chance(50)) ((int *)globals)[OFS_PARM3] = below(30);
		if (chance(50)) ((int *)globals)[OFS_PARM4] = below(300);
		break;
	case CE_HWXBOWSHOOT:
		globals[OFS_PARM3] = chance(40) ? 3 : chance(50) ? 5 : int_value();
		if (globals[OFS_PARM3] == 3) COVER(C_BOLTS3);
		globals[OFS_PARM4] = int_value();
		break;
	default:
		for (int p = 3; p <= 7; ++p)
			if (chance(60))
				globals[OFS_PARM0 + 3 * p] = int_value();
	}
}

/* Slots: some free, some live, some expired; full sometimes. */
static void slots(void)
{
	memset(sv.Effects, 0, sizeof sv.Effects);
	int full = chance(8);
	for (int i = 0; i < MAX_EFFECTS; ++i) {
		if (!full && chance(70))
			continue;
		fill_slot(i, any_type() ? : 1);
		if (full && sv.Effects[i].expire_time && !(sv.Effects[i].expire_time > sv.time + 1e6))
			sv.Effects[i].expire_time = 0;
	}
	if (full && chance(50))	/* one expired slot near the end */
		sv.Effects[MAX_EFFECTS - 1 - below(4)].expire_time = (float)(sv.time - 1);
}

static void note_type(int which, int type)
{
	if (obs && type >= 0 && type < 256)
		obs->types[which][type] = 1;
}

/* ------------------------------------------------------------------------ */
/* Save files for SV_LoadEffects                                             */

static char text[FILEMAX];
static int textlen;
static void put(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(text + textlen, sizeof text - textlen, fmt, args);
	va_end(args);
	if (n > 0 && textlen + n < (int)sizeof text)
		textlen += n;
}

/* Fields per type as SV_SaveEffects writes them: f a float, d an int, and
 * an upper-case letter for one followed by a newline. */
static const char *fields_of(int type)
{
	switch (type) {
	case CE_RAIN: return "ffffffffffffddF";
	case CE_FOUNTAIN: return "fffffffffdD";
	case CE_QUAKE: return "fffF";
	case CE_WHITE_SMOKE: case CE_GREEN_SMOKE: case CE_GREY_SMOKE: case CE_RED_SMOKE:
	case CE_SLOW_WHITE_SMOKE: case CE_TELESMK1: case CE_TELESMK2: case CE_GHOST: case CE_REDCLOUD:
	case CE_ACID_MUZZFL: case CE_FLAMESTREAM: case CE_FLAMEWALL: case CE_FLAMEWALL2: case CE_ONFIRE:
	case CE_RIPPLE: return "ffffffF";
	case CE_BONESHRAPNEL: case CE_HWBONEBALL: return "ffffffffffff";
	case CE_BONESHARD: case CE_HWRAVENSTAFF: case CE_HWRAVENPOWER: case CE_HWMISSILESTAR:
	case CE_HWEIDOLONSTAR: case CE_TRIPMINESTILL: case CE_TRIPMINE: return "ffffff";
	case CE_DEATHBUBBLES: return "fffdd";
	case CE_HWDRILLA: return "fffffff";
	case CE_SCARABCHAIN: return "fffddd";
	case CE_HWSHEEPINATOR: case CE_HWXBOWSHOOT: return "ffffffddd";
	case CE_FLOOR_EXPLOSION3: case 0: case 75: return "ffF";
	default: return "ffF";
	}
}

static void put_float(void)
{
	switch (below(12)) {
	case 0: put("nan "); break;
	case 1: put("-inf "); break;
	case 2: put("1e39 "); break;
	case 3: put("0x1p-3 "); break;
	case 4: put("%g ", value()); break;
	default: put("%f ", (double)frand(-5000, 5000)); break;
	}
}
static void put_int(void)
{
	switch (below(10)) {
	case 0: put("2147483648 "); break;
	case 1: put("-%d ", below(1000)); break;
	case 2: put("3.5 "); break;
	default: put("%d ", below(5000)); break;
	}
}

static void save_text(void)
{
	textlen = 0;
	int total = below(12);
	int stated = chance(85) ? total : (int[]){-1, MAX_EFFECTS + 1, total + 1, total - 1}[below(4)];
	if (chance(4))
		put("Effect %d\n", stated);
	else if (chance(3))
		put("Effects: x\n");
	else
		put("Effects: %d\n", stated);
	if (chance(5)) {
		total = MAX_EFFECTS;
		textlen = 0;
		put("Effects: %d\n", total);
	}
	for (int n = 0; n < total; ++n) {
		int idx = chance(95) ? below(MAX_EFFECTS) : (int[]){-1, MAX_EFFECTS, 1000}[below(3)];
		int type = chance(93) ? 1 + below(74) : (int[]){0, CE_FLOOR_EXPLOSION3, 75, -4}[below(4)];
		note_type(3, type);
		if (chance(2)) put("Effectz: %d ", idx);
		else put("Effect: %d ", idx);
		if (chance(2)) put("x%d %f: ", type, (double)frand(0, 200));
		/* An expire time the scan gives up on partway, with good fields
		 * after it: only the header's own count fails the slot. */
		else if (chance(3)) put("%d %s ", type, (const char *[]){"1e", "-", "+e", "."}[below(4)]);
		else if (chance(2)) put("%d %f ", type, (double)frand(0, 200));	/* no colon */
		else put("%d %f: ", type, chance(10) ? (double)value() : (double)frand(0, 200));
		/* #1156: a body's line goes on with velocity and skin when set */
		const char *f = type == CE_TELEPORTERBODY && chance(50) ? "fffffffF" : fields_of(type);
		/* #1173: a smoke's line goes on with the frame when set */
		if (!strcmp(f, "ffffffF") && chance(50))
			f = "fffffffF";
		int drop = chance(4) ? below((int)strlen(f)) : -1;
		for (int i = 0; f[i]; ++i) {
			if (i == drop) {
				put(chance(50) ? "abc " : "");
				continue;
			}
			if (f[i] == 'f' || f[i] == 'F') put_float(); else put_int();
			if (f[i] == 'F' || f[i] == 'D') put("\n");
		}
		if (chance(10)) put("\n");
	}
	if (chance(10))
		textlen = below(textlen + 1);	/* truncated */
	load_text = text;
	load_len = textlen;
	load_pos = 0;
}

/* ------------------------------------------------------------------------ */
/* Seeded runs.                                                             */

enum op { OP_PARSE, OP_SEND, OP_MULTI, OP_SEED, OP_SAVE, OP_LOAD, OP_MIXED, OP_COUNT };


static sizebuf_t *some_buffer(void)
{
	if (chance(75))
		return NULL;
	COVER(C_TO_BUFFER);
	return chance(50) ? &sv.reliable_datagram : &svs.clients[below(MAX_CLIENTS)].netchan.message;
}

static void parse_one(int side)
{
	static const int edict_types[] = {CE_DEATHBUBBLES, CE_SCARABCHAIN, CE_HWXBOWSHOOT, CE_HWSHEEPINATOR};
	int type = chance(16) ? edict_types[below(4)] : any_type();
	start_parms(type);
	int byte_type = (int)(byte)(int)globals[OFS_PARM0];
	if (isnan(globals[OFS_PARM0]) || fabsf(globals[OFS_PARM0]) >= 2147483648.0f)
		byte_type = 0;
	note_type(0, byte_type);
	/* Which slot the scan will find, for the floors. */
	int idx;
	for (idx = 0; idx < MAX_EFFECTS; ++idx)
		if (!sv.Effects[idx].type || (sv.Effects[idx].expire_time && sv.Effects[idx].expire_time <= sv.time))
			break;
	if (idx == MAX_EFFECTS) COVER(C_FULL);
	else if (sv.Effects[idx].type) COVER(C_EXPIRED_REUSE);
	int bad = byte_type < 1 || byte_type > 74;
	if (bad) COVER(C_BAD_PARSE);
	if (byte_type == CE_DEATHBUBBLES) COVER(C_BUBBLE_SENT);
	if (obs) {
		obs->bad_slot = bad && idx < MAX_EFFECTS ? idx : -1;
		obs->return_before = globals[OFS_RETURN];
	}
	sizebuf_t *sb = some_buffer();
	int floor3 = byte_type == CE_FLOOR_EXPLOSION3;
	static struct EffectT before[MAX_EFFECTS];
	int sb_before = sb ? sb->cursize : 0, multicast_before = sv.multicast.cursize;
	if (floor3) {
		COVER(C_FLOOR3_DROPPED);
		memcpy(before, sv.Effects, sizeof before);
	}
	logi(L_CALL); logi(OP_PARSE);
	CALL(SV_ParseEffect, sb);
	if (obs && floor3) {
		/* #1156: dropped, even with every slot taken: no slot touched,
		 * nothing written, and -1 back. */
		if (memcmp(before, sv.Effects, sizeof before) || globals[OFS_RETURN] != -1 ||
		    (sb ? sb->cursize : 0) != sb_before || sv.multicast.cursize != multicast_before)
			obs->violation |= 32;
	} else if (obs) {
		obs->bad_slot = -1;
		/* #1156: the slot just claimed is not free at once. */
		const struct EffectT *e = &sv.Effects[idx];
		if (isfinite(sv.time) && (e->type != byte_type || (e->expire_time && !(e->expire_time > sv.time))))
			obs->violation |= 1;
		/* #1201: a bone shrapnel or bone ball spins by PARM2, the
		 * velocity, as stock HexenWorld servers send it */
		if ((byte_type == CE_BONESHRAPNEL || byte_type == CE_HWBONEBALL) && e->type == byte_type &&
		    memcmp(e->ef.Missile.avelocity, &globals[OFS_PARM2], sizeof (vec3_t)))
			obs->violation |= 16;
	}
}

static void send_one(int side)
{
	int idx = below(MAX_EFFECTS);
	int type = chance(5) ? CE_DEATHBUBBLES : any_type();
	fill_slot(idx, type);
	note_type(1, type);
	if (type < 1 || type > 74 || type == CE_FLOOR_EXPLOSION3) COVER(C_BAD_SEND);
	if (type == CE_DEATHBUBBLES && chance(40))
		sv.Effects[idx].ef.Bubble.owner = chance(50) ? sv.num_edicts : -1 - below(5);
	if (type == CE_DEATHBUBBLES) {
		int owner = sv.Effects[idx].ef.Bubble.owner;
		COVER(owner < 0 || owner >= sv.num_edicts ? C_BUBBLE_RANGE : C_BUBBLE_SENT);
	}
	sizebuf_t *sb = some_buffer();
	logi(L_CALL); logi(OP_SEND); logi(idx);
	CALL(SV_SendEffect, sb, idx);
}

static void multi_one(int side)
{
	globals_random();
	globals[OFS_PARM0] = chance(85) ? CE_HWRAVENPOWER : PICK(CE_HWRAVENPOWER + 256, 52, NAN, -203);
	int byte_type = isnan(globals[OFS_PARM0]) ? 0 : (int)(byte)(int)globals[OFS_PARM0];
	COVER(byte_type == CE_HWRAVENPOWER ? C_MULTI : C_MULTI_BAD);
	int free_slots = 0;
	for (int i = 0; i < MAX_EFFECTS; ++i)
		free_slots += !sv.Effects[i].type || (sv.Effects[i].expire_time && sv.Effects[i].expire_time <= sv.time);
	if (byte_type == CE_HWRAVENPOWER && free_slots < 3) COVER(C_MULTI_FULL);
	if ((float)(sv.time + 10) <= sv.time) COVER(C_SAME_SLOT);
	sizebuf_t *sb = chance(80) ? &sv.reliable_datagram : &svs.clients[below(MAX_CLIENTS)].netchan.message;
	int before = sb->cursize;
	float parms[6];
	memcpy(parms, &globals[OFS_PARM1], sizeof parms);
	logi(L_CALL); logi(OP_MULTI);
	CALL(SV_ParseMultiEffect, sb);
	/* #1156: three distinct slots, each cleared of its last effect and not
	 * free at once.  The ids are the message's last three bytes. */
	if (obs && byte_type == CE_HWRAVENPOWER && sb->cursize == before + 17) {
		const byte *id = sb->data + before + 14;
		for (int k = 0; k < 3; ++k) {
			struct EffectT want, *e = &sv.Effects[id[k]];
			memset(&want, 0, sizeof want);
			want.type = CE_HWRAVENPOWER;
			want.expire_time = e->expire_time;
			memcpy(want.ef.Missile.origin, parms, sizeof (vec3_t));
			memcpy(want.ef.Missile.velocity, parms + 3, sizeof (vec3_t));
			if (memcmp(&want, e, sizeof want))
				obs->violation |= 2;
			if (isfinite(sv.time) && !(e->expire_time > sv.time))
				obs->violation |= 4;
		}
		if (isfinite(sv.time) && (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]))
			obs->violation |= 4;
	}
}

static void ids(int side, int n)
{
	COVER(C_IDS);
	for (int i = 0; i < n; ++i) {
		float id = CALL(SV_GetMultiEffectId);
		logi(L_RETURN); logw(&id, sizeof id);
	}
}

static void seeds(int side)
{
	COVER(C_SEED);
	if (chance(80)) {
		int s = chance(50) ? below(20000) - 5000 : (int)next();
		if (chance(5)) s = chance(50) ? INT_MIN : INT_MAX;
		logi(L_CALL); logi(OP_SEED); logi(s);
		CALL(SV_setseed, s);
	}
	/* The seed value each call reached: the IEEE C and the Rust round 15 of
	 * the 9968 quotients differently by design, which directed() pins bit
	 * for bit; here the sequence is what has to agree. */
	for (int i = below(40); i >= 0; --i) {
		float r = CALL(SV_seedrand);
		logi(L_RETURN); logi((int)lrintf(r * 9968.0f));
	}
}

/* The whole case: fixture, then the calls, in one child. */
static void scenario(int side, uint64_t s)
{
	/* A directed stream supplied by the parent; random load text is
	 * generated only in the child below. */
	if (load_text) {
		memset(sv.Effects, 0x5a, sizeof sv.Effects);
		save_file = open_file(1);
		CALL(SV_LoadEffects, save_file);
		return;
	}
	enum op op = (enum op)(s % OP_COUNT);
	finite_mode = (int)(s / OP_COUNT % 3);
	rng = s * 0x2545f4914f6cdd1dull + 7;

	sv.time = chance(90) ? 100 + below(4000) * 0.25 : PICK(5e8f, 1e9f, 3e9f, 1e12f, 0, NAN, INFINITY);
	sv_ce_scale.value = PICK(1, 1, 1, 0, -1, 0.25f, NAN, INFINITY);
	if (!(sv_ce_scale.value > 0)) COVER(C_SCALE_OFF);
	edicts();
	clients();
	visibility();
	SZ_Init(&sv.multicast, sv.multicast_buf, chance(5) ? 24 : MAX_MSGLEN);
	sv.multicast.allowoverflow = true;
	sv.multicast.cursize = chance(10) ? below(8) : 0;
	SZ_Init(&sv.reliable_datagram, sv.reliable_datagram_buf, chance(5) ? 30 : MAX_MSGLEN);
	sv.reliable_datagram.allowoverflow = true;
	clients_multicast = (unsigned)next();
	slots();
	globals_random();
	if (obs) {
		obs->nan_in = isnan(sv.time) | isnan(sv_ce_scale.value) << 1;
		for (int i = 0; i < MAX_EFFECTS; ++i)
			if (sv.Effects[i].type && isnan(sv.Effects[i].expire_time))
				obs->nan_in |= 4;
	}

	switch (op) {
	case OP_PARSE:
		for (int n = 1 + below(6); n > 0; --n) {
			parse_one(side);
			if (chance(50)) sv.time += PICK(0.5f, 1, 2, 11, 31);
		}
		break;
	case OP_SEND:
		for (int n = 1 + below(4); n > 0; --n)
			send_one(side);
		break;
	case OP_MULTI:
		if (chance(30)) ids(side, below(4));
		multi_one(side);
		ids(side, below(11));
		if (chance(30)) { multi_one(side); ids(side, below(6)); }
		break;
	case OP_SEED:
		seeds(side);
		if (chance(30)) seeds(side);
		break;
	case OP_SAVE:
		COVER(C_SAVE);
		/* Mostly types it can save, so a run writes many slots. */
		if (chance(75))
			for (int i = 0; i < MAX_EFFECTS; ++i)
				if (sv.Effects[i].type > 74 || sv.Effects[i].type == CE_FLOOR_EXPLOSION3)
					sv.Effects[i].type = 1 + below(71);
		for (int i = 0; i < MAX_EFFECTS; ++i)
			note_type(2, sv.Effects[i].type);
		for (int i = 0; i < MAX_EFFECTS; ++i)
			if (sv.Effects[i].type && (sv.Effects[i].type > 74 || sv.Effects[i].type == CE_FLOOR_EXPLOSION3))
				COVER(C_BAD_SAVE);
		save_file = open_file(0);
		logi(L_CALL); logi(OP_SAVE);
		CALL(SV_SaveEffects, save_file);
		break;
	case OP_LOAD:
		save_text();
		save_file = open_file(1);
		logi(L_CALL); logi(OP_LOAD);
		CALL(SV_LoadEffects, save_file);
		COVER(C_LOAD_OK);
		break;
	case OP_MIXED:
		for (int n = 2 + below(8); n > 0; --n) {
			switch (below(4)) {
			case 0: parse_one(side); break;
			case 1: send_one(side); break;
			case 2: multi_one(side); ids(side, below(4)); break;
			default: seeds(side); break;
			}
			sv.time += PICK(0, 0.5f, 3, 12);
		}
		break;
	default: break;
	}
}

static int records, children, fatals;

static pid_t run(int side, uint64_t s, struct observation *into)
{
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		obs = into;
		memset(obs, 0, offsetof (struct observation, clients));
		obs->filelen = obs->restlen = 0;
		obs->bad_slot = -1;
		scenario(side, s);
		capture(0);
		leave(0);
	}
	++children;
	return pid;
}

static void reap(pid_t pid, struct observation *from)
{
	int status;
	CHECK(waitpid(pid, &status, 0) == pid);
	CHECK(WIFEXITED(status));
	CHECK(WEXITSTATUS(status) == from->status);
}

#ifdef GENERATE
static const char *differ(const struct observation *a, const struct observation *b)
{
	if (a->status != b->status) return "status";
	if (a->loglen != b->loglen || memcmp(a->log, b->log, a->loglen)) return "engine call log";
	if (memcmp(a->effects, b->effects, sizeof a->effects)) return "effect slots";
	if (a->mask != b->mask) return "clients_multicast";
	if (memcmp(&a->multicast, &b->multicast, sizeof a->multicast) ||
	    memcmp(a->multicast_buf, b->multicast_buf, sizeof a->multicast_buf)) return "sv.multicast";
	if (memcmp(&a->reliable, &b->reliable, sizeof a->reliable) ||
	    memcmp(a->reliable_buf, b->reliable_buf, sizeof a->reliable_buf)) return "sv.reliable_datagram";
	if (memcmp(a->globals, b->globals, sizeof a->globals)) return "QuakeC globals";
	for (int i = 0; i < MAX_CLIENTS; ++i)
		if (memcmp(&a->clients[i], &b->clients[i], sizeof a->clients[i])) return "client buffers";
	if (a->filelen != b->filelen || memcmp(a->file, b->file, a->filelen)) return "save file";
	if (a->restlen != b->restlen || memcmp(a->rest, b->rest, a->restlen)) return "unread save file";
	if (a->closed != b->closed) return "fclose";
	return NULL;
}
#endif

/* The #1156 invariants, on one side's own results: a run's violation bits,
 * and a bad starteffect type, fatal, must leave the slot the scan found
 * unclaimed and OFS_RETURN as it was. */
static unsigned check_1156(const struct observation *o)
{
	unsigned v = o->violation;
	if (o->status == 100 + L_RUNERROR && o->bad_slot >= 0 &&
	    (o->effects[o->bad_slot].type != 0 ||
	     memcmp(&o->globals[OFS_RETURN], &o->return_before, sizeof (float))))
		v |= 8;
	return v;
}

#ifdef GENERATE
static int fastmath = 1;
static int fast_cases[3], fast_differ[3];	/* by fixture: finite, NaN, infinity without NaN */
static const char *fast_where[3];
static int fast_why[8];	/* NaN differences by obs->nan_in */
#endif

/* An FNV-style fold over 64-bit words, then the trailing bytes. Lengths
 * are already in the observation header. Read unaligned words via memcpy. */
static uint64_t fold(uint64_t h, const void *ptr, size_t n)
{
	const byte *p = ptr;
	while (n >= 8) {
		uint64_t word;
		memcpy(&word, p, sizeof word);
		h = (h ^ word) * UINT64_C(1099511628211);
		p += 8;
		n -= 8;
	}
	while (n--)
		h = (h ^ *p++) * UINT64_C(1099511628211);
	return h;
}

/* Pointers differ between executables. Assert identity before erasing
 * addresses. Directed load streams run before buffers are initialized. */
static void canonical(sizebuf_t *buf, byte *data)
{
	CHECK(buf->data == (load_text ? NULL : data) && buf->name == NULL);
	buf->data = NULL;
}

static void emit(struct observation *o)
{
	canonical(&o->multicast, sv.multicast_buf);
	canonical(&o->reliable, sv.reliable_datagram_buf);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		canonical(&o->clients[i].message, svs.clients[i].netchan.message_buf);
		canonical(&o->clients[i].datagram, svs.clients[i].datagram_buf);
	}
	uint64_t h = fold(UINT64_C(14695981039346656037), o, offsetof(struct observation, file));
	h = fold(h, o->file, o->filelen);
	h = fold(h, o->rest, o->restlen);
	h = fold(h, o->log, o->loglen);
	printf("%c %d %016llx\n", load_text ? 'D' : 'S', o->status, (unsigned long long)h);
}

static void record(uint64_t s, struct observation *c)
{
	seed = s;
	phase = PRIMARY ? "Rust child" : "IEEE C child";
	reap(run(PRIMARY, s, c), c);
	unsigned v = check_1156(c);
	if (v) {
		fprintf(stderr, "#1156 invariant broken: %#x (1 starteffect slot free at once, "
		        "2 multieffect slot not cleared, 4 multieffect slot reused or free at once, "
		        "8 bad starteffect type claimed its slot, 16 bone spin not PARM2 (#1201), "
		        "32 CE_FLOOR_EXPLOSION3 not dropped)\n", v);
		phase = "#1156 effect slots";
		CHECK(!"a #1156 invariant");
	}
	for (int k = 0; k < C_COUNT; ++k)
		coverage[k] += !!(c->cover & (1ull << k));
	for (int w = 0; w < 4; ++w)
		for (int t = 0; t < 256; ++t)
			type_floor[w][t] += c->types[w][t];
	fatals += c->status != 0;
	++records;
#ifdef GENERATE
	if (fastmath) {
		struct observation *f = c + 1;
		phase = "fast-math C child";
		reap(run(2, s, f), f);
		int kind = c->drew & 1 ? 1 : c->drew & 2 ? 2 : 0;
		++fast_cases[kind];
		const char *fw = differ(f, c);
		if (fw) {
			++fast_differ[kind];
			fast_where[kind] = fw;
			++fast_why[c->nan_in & 7];
			phase = "fast-math C on a fixture without NaN";
			if (kind != 1)
				fprintf(stderr, "fast-math differs in %s\n", fw);
			CHECK(kind == 1);
		}
	}
#endif
	phase = "record";
	emit(c);
}

/* ------------------------------------------------------------------------ */
/* Directed cases: readings against hand-computed bytes, so both sides      */
/* being wrong the same way is caught too.                                  */

/* record() includes the slots (including partial writes) and the entire
 * call log. Also require the exact unread suffix and close-before-error
 * order, distinguishing scan failures from out-of-range values. */
static void directed_streams(struct observation *c)
{
	static const char failed[] = "Error while loading effects.";
	static const struct { const char *consumed, *rest, *error; } cases[] = {
		{ "Effects: ", "x\n", failed },
		{ "Effects: 257\n", "Effect: 1", "SV_LoadEffects: bad numeffects" },
		{ "Effects: 1\nEffect: ", "x 3 1: 2", failed },
		{ "Effects: 1\nEffect: 256 ", "3 1: 2", "SV_LoadEffects: bad index" },
		{ "Effects: 1\nEffect: 17 999 ", "x: 2", "SV_LoadEffects: bad type" },
		/* Both conversions succeed even when the colon doesn't match. */
		{ "Effects: 1\nEffect: 17 3 1 2 3 4 5\n", "ENTITIES", NULL },
		/* Unlike H2 smoke, HW skips horizontal blanks before deciding
		 * whether a tail follows, and pushes back a non-blank. */
		{ "Effects: 1\nEffect: 17 4 1: 1 2 3 4 5 6 .5 \t\r\n\n\t ", "ENTITIES", NULL },
		{ "Effects: 1\nEffect: 17 4 1: 1 2 3 4 5 6 .5", "x2.5\n", failed },
		{ "Effects: 1\nEffect: 17 39 1: 1 2 3 \t-2 4 5 ", "x\n", failed },
		/* A failed count leaves .25 for the rain wait. */
		{ "Effects: 1\nEffect: 17 1 1: 1 2 3 4 5 6 7 8 9 10 11 12 13 .25\n", "ENTITIES", failed },
		/* A malformed expiry still replaces the previous slot and reads
		 * the payload, but not the next record. */
		{ "Effects: 3\nEffect: 17 39 1: 1 2 3 4 5 6 7\nEffect: 17 3 - 8 9 10 11\n",
		  "Effect: 18 3 0: 1 2 3 4\n", failed },
	};
	for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
		textlen = 0;
		put("%s%s", cases[i].consumed, cases[i].rest);
		load_text = text;
		load_len = textlen;
		load_pos = 0;
		record(i, c);
		phase = "directed stream boundary";
		CHECK(c->restlen == strlen(cases[i].rest) && !memcmp(c->rest, cases[i].rest, c->restlen));
		if (cases[i].error) {
			const int calls[] = {L_FCLOSE, L_ERROR};
			CHECK(c->status == 100 + L_ERROR && c->closed);
			CHECK(c->loglen == sizeof calls + strlen(cases[i].error) + 1);
			CHECK(!memcmp(c->log, calls, sizeof calls));
			CHECK(!memcmp(c->log + sizeof calls, cases[i].error, strlen(cases[i].error) + 1));
		} else {
			CHECK(!c->status && !c->closed && !c->loglen);
		}
	}
	load_text = NULL;
}

static void directed_reset(void)
{
	memset(&sv.Effects, 0, sizeof sv.Effects);
	memset(arena, 0, (size_t)8 * ESIZE);
	memset(globals, 0, sizeof globals);
	pr_globals = globals;
	pr_edict_size = ESIZE;
	sv.edicts = EDICT(0);
	sv.num_edicts = 8;
	sv.time = 50;
	sv_ce_scale.value = 1;
	rng = 99;
	clients();
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		svs.clients[i].state = cs_free;
		svs.clients[i].netchan.message.cursize = 0;
	}
	visibility();
	SZ_Init(&sv.multicast, sv.multicast_buf, MAX_MSGLEN);
	SZ_Init(&sv.reliable_datagram, sv.reliable_datagram_buf, MAX_MSGLEN);
}

#ifndef GENERATE
/* Probe Rust's return boundary before the C adapters deliver PR_RunError. */
static char run_error[128];

void VM_RecordRunError(const char *fmt, ...)
{
	va_list ap;
	CHECK(!run_error[0]);
	va_start(ap, fmt);
	vsnprintf(run_error, sizeof run_error, fmt, ap);
	va_end(ap);
}

static void directed_status(void)
{
	directed_reset();
	sizebuf_t *out = &sv.reliable_datagram;
	/* Unknown types fail before the header; FLOOR_EXPLOSION3 fails after
	 * it. Neither path copies or clears the pending multicast. */
	sv.Effects[7].type = 255;
	CHECK(SvEffect_Send(out, 7) == SV_EFFECT_BAD_SEND && !sv.multicast.cursize);
	sv.Effects[7].type = CE_FLOOR_EXPLOSION3;
	CHECK(SvEffect_Send(out, 7) == SV_EFFECT_BAD_SEND && !out->cursize);
	static const byte header[] = {svc_start_effect, 7, CE_FLOOR_EXPLOSION3};
	CHECK(sv.multicast.cursize == sizeof header && !memcmp(sv.multicast.data, header, sizeof header));

	directed_reset();
	for (int i = 2; i < MAX_EFFECTS; ++i)
		sv.Effects[i].type = CE_RAIN;
	globals[OFS_PARM0] = CE_HWRAVENPOWER;
	CHECK(SvEffect_ParseMulti(out) == SV_EFFECT_FULL);
	CHECK(out->cursize == 16 && out->data[14] == 0 && out->data[15] == 1);
	CHECK(sv.Effects[0].type == CE_HWRAVENPOWER && sv.Effects[1].type == CE_HWRAVENPOWER);
	/* Single-effect parse scans before type validation; multi does not. */
	globals[OFS_PARM0] = 255;
	CHECK(SvEffect_Parse(out) == SV_EFFECT_FULL);
	CHECK(SvEffect_ParseMulti(out) == SV_EFFECT_BAD_MULTI);
	sv.Effects[1].type = 0;
	CHECK(SvEffect_Parse(out) == SV_EFFECT_BAD_PARSE && out->cursize == 16);
	globals[OFS_PARM0] = CE_SM_EXPLOSION;
	CHECK(SvEffect_Parse(out) == SV_EFFECT_OK && globals[OFS_RETURN] == 1 && out->cursize == 25);

	directed_reset();
	sv.Effects[7].type = CE_SM_EXPLOSION;
	CHECK(!SV_TrySendEffect(out, 7) && !run_error[0] && out->cursize == 9);
	sv.Effects[7].type = CE_FLOOR_EXPLOSION3;
	CHECK(SV_TrySendEffect(out, 7) && !strcmp(run_error, "SV_SendEffect: bad type"));
	CHECK(out->cursize == 9 && sv.multicast.cursize == sizeof header);
	CHECK(!memcmp(sv.multicast.data, header, sizeof header));

	char data[256] = "Effects: 2\nEffect: 7 999 x\nEffect: 8 3 0: 1 2 3 4\n";
	FILE *file = fmemopen(data, strlen(data), "r");
	CHECK(file);
	sv_effect_file_result_t result = SvEffect_Load(file);
	CHECK(result.status == SV_EFFECT_BAD_TYPE && result.index == 7);
	CHECK(sv.Effects[7].type == 999 && !sv.Effects[8].type && fgetc(file) == 'x');
	fclose(file);
	file = fmemopen(data, sizeof data, "w");
	CHECK(file);
	result = SvEffect_Save(file);
	CHECK(result.status == SV_EFFECT_BAD_TYPE && result.index == 7);
	fclose(file);
	CHECK(!strcmp(data, "Effects: 1\nEffect: 7 999 0.000000: "));
}
#endif

/* SV_seedrand's result for a seed value: the IEEE C's quotient, or the
 * -ffast-math reciprocal product the engine ships and the Rust gives. */
static float quotient(int side, unsigned v)
{
	return side ? (float)v * (1.0f / 9968.0f) : (float)v / 9968.0f;
}

static void directed(int side)
{
	phase = side == 1 ? "directed (Rust)" : side ? "directed (fast C)" : "directed (IEEE C)";
	logging = 0;
#ifndef GENERATE
	directed_status();
#endif

	/* A crossbow volley with bolts 1 and 3 turned, into a buffer. */
	directed_reset();
	struct EffectT *e = &sv.Effects[9];
	e->type = CE_HWXBOWSHOOT;
	for (int i = 0; i < 6; ++i) { e->ef.Xbow.origin[i][0] = 8 * i; e->ef.Xbow.origin[i][1] = -1; e->ef.Xbow.origin[i][2] = 0.5f; }
	e->ef.Xbow.angle[0] = 90; e->ef.Xbow.angle[1] = 180;
	e->ef.Xbow.vel[1][0] = 45; e->ef.Xbow.vel[1][1] = 270;
	e->ef.Xbow.vel[3][0] = -90; e->ef.Xbow.vel[3][1] = 0;
	e->ef.Xbow.bolts = 5; e->ef.Xbow.randseed = 0x1ab; e->ef.Xbow.turnedbolts = 0x0a; e->ef.Xbow.activebolts = 31;
	sizebuf_t *out = &sv.reliable_datagram;
	CALL(SV_SendEffect, out, 9);
	static const byte volley[] = {
		svc_start_effect, 9, CE_HWXBOWSHOOT, 0x40, 0x01, 0xf8, 0xff, 0x04, 0x00, 64, 128, 5, 0xab, 0x0a, 31,
		0x40, 0x00, 0xf8, 0xff, 0x04, 0x00, 32, 192,	/* bolt 1 */
		0xc0, 0x00, 0xf8, 0xff, 0x04, 0x00, 192, 0	/* bolt 3 */
	};
	CHECK(out->cursize == sizeof volley && !memcmp(out->data, volley, sizeof volley));
	CHECK(sv.multicast.cursize == 0);

	/* Concatenated starts: HW always has byte angles, no smoke frame and
	 * no angle or spin on a shard. Each following opcode must stay aligned. */
	directed_reset();
	e = &sv.Effects[7];
	e->type = CE_FOUNTAIN;
	VectorSet(e->ef.Fountain.angle, 90, -90, 180);
	e->ef.Fountain.color = 0x1234;
	e->ef.Fountain.cnt = 0x1ff;
	CALL(SV_SendEffect, out, 7);
	e = &sv.Effects[8];
	e->type = CE_WHITE_SMOKE;
	e->ef.Smoke.framelength = 0.5f;
	e->ef.Smoke.frame = 3;
	CALL(SV_SendEffect, out, 8);
	e = &sv.Effects[MAX_EFFECTS - 1];
	e->type = CE_BONESHARD;
	e->ef.Missile.velocity[2] = 1;
	e->ef.Missile.angle[0] = 90;
	e->ef.Missile.avelocity[0] = -20;
	CALL(SV_SendEffect, out, MAX_EFFECTS - 1);
	static const byte starts[] = {
		svc_start_effect, 7, CE_FOUNTAIN, 0, 0, 0, 0, 0, 0, 64, 192, 128,
		0, 0, 0, 0, 0, 0, 0x34, 0x12, 0xff,
		svc_start_effect, 8, CE_WHITE_SMOKE, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3f,
		svc_start_effect, MAX_EFFECTS - 1, CE_BONESHARD, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0x3f
	};
	CHECK(out->cursize == sizeof starts && !memcmp(out->data, starts, sizeof starts));

	/* Death bubbles (#1156): the origin tested is edict 3's own, from
	 * EDICT_NUM.  The bytes `owner' bytes into the world edict, which the
	 * old PROG_TO_EDICT of an edict number read, are set to something else,
	 * so the multicast says which was read. */
	directed_reset();
	e = &sv.Effects[4];
	e->type = CE_DEATHBUBBLES;
	e->ef.Bubble.owner = 3;
	e->ef.Bubble.offset[0] = 2.9f; e->ef.Bubble.offset[1] = -1; e->ef.Bubble.offset[2] = 300;
	e->ef.Bubble.count = 7;
	for (int k = 0; k < 3; ++k) EDICT(3)->v.origin[k] = 777 + k;
	byte *raw = arena + 3 + offsetof (edict_t, v.origin);
	for (int k = 0; k < 12; ++k) raw[k] = (byte)(0x40 + k);
	vec3_t expect = {777, 778, 779};
	obs = mmap(NULL, sizeof *obs, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(obs != MAP_FAILED);
	memset(obs, 0, offsetof (struct observation, clients));
	logging = 1;
	CALL(SV_SendEffect, NULL, 4);
	logging = 0;
	int op, number;
	vec3_t tested;
	memcpy(&op, obs->log, sizeof op);
	memcpy(&number, obs->log + sizeof op, sizeof number);
	CHECK(op == L_EDICT_NUM && number == 3);
	const byte *at = obs->log + 2 * sizeof (int);
	memcpy(&op, at, sizeof op);
	memcpy(tested, at + sizeof op, sizeof tested);
	CHECK(op == L_MULTICAST && !memcmp(tested, expect, sizeof tested));
	static const byte bubbles[] = {svc_start_effect, 4, CE_DEATHBUBBLES, 3, 0, 2, 255, 44, 7};
	int staged;
	memcpy(&staged, at + sizeof op + sizeof tested + sizeof (int), sizeof staged);
	CHECK(staged == sizeof bubbles && !memcmp(at + sizeof op + sizeof tested + 2 * sizeof (int), bubbles, sizeof bubbles));
	munmap(obs, sizeof *obs);
	obs = NULL;

	/* An owner past num_edicts sends nothing and leaves client_list. */
	directed_reset();
	e = &sv.Effects[4];
	e->type = CE_DEATHBUBBLES;
	e->ef.Bubble.owner = 8;
	e->client_list = 0x1234;
	CALL(SV_SendEffect, NULL, 4);
	CHECK(sv.multicast.cursize == 0 && e->client_list == 0x1234);

	/* The seeded generator: 0 -> 573 -> (573*877+573) % 9968, then every
	 * value the seed can hold.  The IEEE C divides; the engine's -ffast-math
	 * C multiplies by the float reciprocal, as the client's own copy
	 * (CL_HWEffectRandom, also -ffast-math) does, and the Rust gives that
	 * shipped quotient (see sv_effect_hw.rs). */
	CALL(SV_setseed, 0);
	float r1 = CALL(SV_seedrand), r2 = CALL(SV_seedrand);
	CHECK(r1 == quotient(side, 573) && r2 == quotient(side, (573u * 877 + 573) % 9968));
	for (int v = 0; v < 9968; ++v) {
		CALL(SV_setseed, (v * 8229 + 9615) % 9968);	/* 877^-1 mod 9968 is 8229 */
		float q = CALL(SV_seedrand);
		if (q != quotient(side, v))
			fprintf(stderr, "seedrand: side %d, value %d gave %.9g\n", side, v, q);
		CHECK(q == quotient(side, v));
	}

	/* A multieffect: header, origin, velocity as coords, three free slots;
	 * the ids come back in order, then stale ones. */
	directed_reset();
	sv.Effects[0].type = CE_RAIN;
	sv.Effects[2].type = CE_QUAKE;
	/* #1156: free slot 1 still holds a last effect's fields; they go. */
	sv.Effects[1].client_list = 0x55;
	sv.Effects[1].ef.Missile.angle[0] = 7;
	globals[OFS_PARM0] = CE_HWRAVENPOWER;
	globals[OFS_PARM1] = 1; globals[OFS_PARM1 + 1] = 2; globals[OFS_PARM1 + 2] = 3;
	globals[OFS_PARM2] = -1; globals[OFS_PARM2 + 1] = 0.5f; globals[OFS_PARM2 + 2] = 8;
	CALL(SV_ParseMultiEffect, out);
	static const byte multi[] = {svc_multieffect, CE_HWRAVENPOWER, 8, 0, 16, 0, 24, 0,
	                             0xf8, 0xff, 4, 0, 64, 0, 1, 3, 4};
	CHECK(out->cursize == sizeof multi && !memcmp(out->data, multi, sizeof multi));
	CHECK(sv.Effects[3].type == CE_HWRAVENPOWER && sv.Effects[3].expire_time == 60);
	CHECK(sv.Effects[1].type == CE_HWRAVENPOWER && sv.Effects[1].client_list == 0 &&
	      sv.Effects[1].ef.Missile.angle[0] == 0);
	CHECK(CALL(SV_GetMultiEffectId) == 1 && CALL(SV_GetMultiEffectId) == 3 && CALL(SV_GetMultiEffectId) == 4);
	for (int i = 3; i < 10; ++i)
		CHECK(CALL(SV_GetMultiEffectId) == 0);
#ifndef GENERATE
	/* DEPARTURE: the C reads past MultiEffectIds here. */
	CHECK(SV_GetMultiEffectId() == -1 && SV_GetMultiEffectId() == -1);
#endif

	/* #1156: at sv.time 1e9, (float)(sv.time + 10) is 1e9 itself, which
	 * freed each slot as it was claimed and gave slot 0 three times.  Now
	 * three slots, each expiring at the next float past sv.time. */
	directed_reset();
	sv.time = 1e9;
	globals[OFS_PARM0] = CE_HWRAVENPOWER;
	SZ_Clear(out);
	CALL(SV_ParseMultiEffect, out);
	CHECK(out->cursize == 17 && out->data[14] == 0 && out->data[15] == 1 && out->data[16] == 2);
	for (int i = 0; i < 3; ++i)
		CHECK(sv.Effects[i].type == CE_HWRAVENPOWER && sv.Effects[i].expire_time == 1e9f + 64);
	/* The same for starteffect: two effects, two slots. */
	directed_reset();
	sv.time = 1e9;
	globals[OFS_PARM0] = CE_SM_EXPLOSION;
	CALL(SV_ParseEffect, out);
	CALL(SV_ParseEffect, out);
	CHECK(globals[OFS_RETURN] == 1 && sv.Effects[0].expire_time == 1e9f + 64 &&
	      sv.Effects[1].type == CE_SM_EXPLOSION);
	/* sv.time + n is added in double and rounded once: at 500000011 a
	 * still tripmine's 70 s is 500000096, where rounding sv.time to float
	 * first would give 500000064. */
	directed_reset();
	sv.time = 500000011;
	globals[OFS_PARM0] = CE_TRIPMINESTILL;
	CALL(SV_ParseEffect, out);
	CHECK(sv.Effects[0].type == CE_TRIPMINESTILL && sv.Effects[0].expire_time == 500000096.0f);

	/* #1156: a bad starteffect type (PR_RunError) leaves the slot the scan
	 * found unclaimed and the return value alone.  Fatal, so in a child. */
	directed_reset();
	sv.Effects[0].type = CE_RAIN;
	globals[OFS_PARM0] = 75;
	globals[OFS_RETURN] = -7;
	obs = mmap(NULL, sizeof *obs, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(obs != MAP_FAILED);
	memset(obs, 0, offsetof (struct observation, clients));
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		CALL(SV_ParseEffect, out);
		leave(0);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 100 + L_RUNERROR);
	CHECK(obs->effects[0].type == CE_RAIN && obs->effects[1].type == 0 && obs->globals[OFS_RETURN] == -7);
	munmap(obs, sizeof *obs);
	obs = NULL;

	/* #1156: CE_FLOOR_EXPLOSION3 is dropped, not fatal, even with every
	 * slot taken: nothing written or multicast, no slot touched, -1 back,
	 * and one developer line however many are dropped.  A stock client has
	 * no case for it and would Host_Error, so nothing is the only safe send. */
	directed_reset();
	for (int i = 0; i < MAX_EFFECTS; ++i)
		sv.Effects[i].type = CE_RAIN;
	static struct EffectT kept[MAX_EFFECTS];
	memcpy(kept, sv.Effects, sizeof kept);
	floor3_prints = 0;
	for (int k = 0; k < 3; ++k) {
		globals[OFS_PARM0] = k == 2 ? 256 + CE_FLOOR_EXPLOSION3 : CE_FLOOR_EXPLOSION3;
		globals[OFS_RETURN] = 5;
		CALL(SV_ParseEffect, k ? NULL : out);
		CHECK(globals[OFS_RETURN] == -1 && out->cursize == 0 && sv.multicast.cursize == 0);
		CHECK(!memcmp(kept, sv.Effects, sizeof kept));
	}
	CHECK(floor3_prints == 1);

	/* starteffect: the type byte wraps (256 + CE_RIPPLE), the slot is the
	 * first expired one, and the return value is its index. */
	directed_reset();
	sv.Effects[0].type = CE_RAIN;
	sv.Effects[1].type = CE_ICEHIT; sv.Effects[1].expire_time = 50;
	globals[OFS_PARM0] = 256 + CE_RIPPLE;
	globals[OFS_PARM1] = 16; globals[OFS_PARM2] = 1.5f; globals[OFS_PARM3] = 0.125f;
	CALL(SV_ParseEffect, out);
	CHECK(globals[OFS_RETURN] == 1 && sv.Effects[1].type == CE_RIPPLE && sv.Effects[1].expire_time == 51);
	static const byte ripple[] = {svc_start_effect, 1, CE_RIPPLE, 128, 0, 0, 0, 0, 0,
	                              0, 0, 0xc0, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3e};
	CHECK(out->cursize == sizeof ripple && !memcmp(out->data, ripple, sizeof ripple));

	/* Save, then load the same text back: the slots return as saved. */
	directed_reset();
	/* HW's shard stops at velocity and the crossbow takes origin[5].
	 * Both end in a space, even at the end of the effects section. */
	sv.Effects[0].type = CE_BONESHARD;
	VectorSet(sv.Effects[0].ef.Missile.velocity, 1, -2, 3);
	sv.Effects[5].type = CE_SCARABCHAIN; sv.Effects[5].expire_time = 2.5f;
	sv.Effects[5].ef.Chain.origin[0] = 1.25f; sv.Effects[5].ef.Chain.owner = 4;
	sv.Effects[5].ef.Chain.material = 2; sv.Effects[5].ef.Chain.tag = 9;
	sv.Effects[7].type = CE_QUAKE; sv.Effects[7].ef.Quake.radius = 300;
	e = &sv.Effects[MAX_EFFECTS - 1];
	e->type = CE_HWXBOWSHOOT;
	VectorSet(e->ef.Xbow.origin[5], 2, 3, 4);
	VectorSet(e->ef.Xbow.angle, 5, 6, 7);
	e->ef.Xbow.bolts = 5; e->ef.Xbow.activebolts = 31; e->ef.Xbow.turnedbolts = 10;
	struct EffectT before[MAX_EFFECTS];
	memcpy(before, sv.Effects, sizeof before);
	e->ef.Xbow.origin[0][0] = 99;
	e->ef.Xbow.randseed = 42;
	sv.Effects[0].ef.Missile.angle[0] = 45;
	char saved[512];
	FILE *mem = fmemopen(saved, sizeof saved, "w");
	CALL(SV_SaveEffects, mem);
	long end = ftell(mem);
	CHECK(fputs("ENTITIES", mem) >= 0);
	CHECK(fclose(mem) == 0);
	char want[512];
	snprintf(want, sizeof want, "Effects: 4\n"
		"Effect: 0 %d 0.000000: 0.000000 0.000000 0.000000 1.000000 -2.000000 3.000000 "
		"Effect: 5 49 2.500000: 1.250000 0.000000 0.000000 4 2 9 "
		"Effect: 7 3 0.000000: 0.000000 0.000000 0.000000 300.000000\n"
		"Effect: 255 %d 0.000000: 2.000000 3.000000 4.000000 5.000000 6.000000 7.000000 5 31 10 ",
		CE_BONESHARD, CE_HWXBOWSHOOT);
	CHECK(end == (long)strlen(want) && !memcmp(saved, want, end));
	sv.Effects[5].ef.Chain.velocity[0] = 99;	/* not saved, so cleared by the load */
	mem = fmemopen(saved, strlen(saved), "r");
	CALL(SV_LoadEffects, mem);
	CHECK(ftell(mem) == end && fgetc(mem) == 'E');
	fclose(mem);
	CHECK(!memcmp(before, sv.Effects, sizeof before));

	/* #1156: a teleporter body's velocity and skin survive a save and a
	 * load; a body without them is saved as the old line, origin only. */
	directed_reset();
	sv.Effects[2].type = CE_TELEPORTERBODY; sv.Effects[2].expire_time = 1;
	VectorSet(sv.Effects[2].ef.Teleporter.origin, 5, 6, 7);
	VectorSet(sv.Effects[2].ef.Teleporter.velocity[0], 1, 2, 3);
	sv.Effects[2].ef.Teleporter.skinnum = 4;
	sv.Effects[3].type = CE_TELEPORTERBODY;
	VectorSet(sv.Effects[3].ef.Teleporter.origin, 8, 9, 10);
	sv.Effects[4].type = CE_TELEPORTERBODY;
	sv.Effects[4].ef.Teleporter.skinnum = -0.0f;	/* -0 is not set */
	sv.Effects[5].type = CE_TELEPORTERBODY;
	sv.Effects[5].ef.Teleporter.skinnum = 9;	/* the last field alone needs the full tail */
	memset(saved, 0, sizeof saved);
	mem = fmemopen(saved, sizeof saved, "w");
	CALL(SV_SaveEffects, mem);
	fclose(mem);
	static const char bodies[] = "Effects: 4\n"
		"Effect: 2 39 1.000000: 5.000000 6.000000 7.000000 1.000000 2.000000 3.000000 4.000000\n"
		"Effect: 3 39 0.000000: 8.000000 9.000000 10.000000\n"
		"Effect: 4 39 0.000000: 0.000000 0.000000 0.000000\n"
		"Effect: 5 39 0.000000: 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 9.000000\n";
	CHECK(!strcmp(saved, bodies));
	sv.Effects[4].ef.Teleporter.skinnum = 0;
	memcpy(before, sv.Effects, sizeof before);
	mem = fmemopen(saved, strlen(saved), "r");
	CALL(SV_LoadEffects, mem);
	fclose(mem);
	CHECK(!memcmp(before, sv.Effects, sizeof before));

	/* A save before #1156, origin only, loads as it always did and the
	 * effect after it too: CRLF, blanks before the line end, and EOF. */
	static const char *const old_saves[] = {
		"Effects: 2\r\nEffect: 2 39 1.0: 5 6 7\r\nEffect: 3 3 0.0: 1 2 3 4\r\n",
		"Effects: 2\nEffect: 2 39 1.0: 5 6 7 \t\n\nEffect: 3 3 0.0: 1 2 3 4\n",
		"Effects: 2\nEffect: 3 3 0.0: 1 2 3 4\nEffect: 2 39 1.0: 5 6 7",
	};
	for (size_t i = 0; i < sizeof old_saves / sizeof old_saves[0]; ++i) {
		directed_reset();
		sv.Effects[2].ef.Teleporter.skinnum = 9;	/* the load clears it */
		mem = fmemopen((void *)old_saves[i], strlen(old_saves[i]), "r");
		CALL(SV_LoadEffects, mem);
		fclose(mem);
		CHECK(sv.Effects[2].type == CE_TELEPORTERBODY && sv.Effects[2].expire_time == 1 &&
		      sv.Effects[2].ef.Teleporter.origin[2] == 7 && sv.Effects[2].ef.Teleporter.skinnum == 0 &&
		      sv.Effects[2].ef.Teleporter.velocity[0][0] == 0);
		CHECK(sv.Effects[3].type == CE_QUAKE && sv.Effects[3].ef.Quake.radius == 4);
	}

	/* A line that goes on must bring all four: fatal, so in a child. */
	static char short_tail[] = "Effects: 1\nEffect: 2 39 1.0: 5 6 7 1 2\n";
	pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		CHECK(freopen("/dev/null", "w", stderr));	/* the expected SV_Error */
		mem = fmemopen(short_tail, strlen(short_tail), "r");
		CALL(SV_LoadEffects, mem);
		leave(0);
	}
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 100 + L_ERROR);

	/* #1201: a bone ball spins by PARM2, the velocity, as stock
	 * HexenWorld servers send it; the gamecode's PARM4 spin is ignored.
	 * The wire carries the spin as its last three floats. */
	directed_reset();
	globals[OFS_PARM0] = CE_HWBONEBALL;
	VectorSet(&globals[OFS_PARM1], 1, 2, 3);
	VectorSet(&globals[OFS_PARM2], 400, 500, 600);
	VectorSet(&globals[OFS_PARM3], 7, 8, 9);
	VectorSet(&globals[OFS_PARM4], -777, 333, 111);
	CALL(SV_ParseEffect, out);
	CHECK(sv.Effects[0].type == CE_HWBONEBALL && sv.Effects[0].ef.Missile.velocity[0] == 400 &&
	      sv.Effects[0].ef.Missile.avelocity[0] == 400 && sv.Effects[0].ef.Missile.avelocity[1] == 500 &&
	      sv.Effects[0].ef.Missile.avelocity[2] == 600);
	{
		float spin[3];
		CHECK(out->cursize >= 12);
		memcpy(spin, out->data + out->cursize - 12, 12);
		CHECK(spin[0] == 400 && spin[1] == 500 && spin[2] == 600);
	}

	/* #1173: a smoke's frame survives a save and a load; one without a
	 * frame is saved as the old line. */
	directed_reset();
	sv.Effects[2].type = CE_FLAMEWALL; sv.Effects[2].expire_time = 1;
	VectorSet(sv.Effects[2].ef.Smoke.origin, 1, 2, 3);
	VectorSet(sv.Effects[2].ef.Smoke.velocity, 4, 5, 6);
	sv.Effects[2].ef.Smoke.framelength = 0.5f; sv.Effects[2].ef.Smoke.frame = 3;
	sv.Effects[3].type = CE_WHITE_SMOKE;
	sv.Effects[3].ef.Smoke.framelength = 0.25f; sv.Effects[3].ef.Smoke.frame = -0.0f;
	memset(saved, 0, sizeof saved);
	mem = fmemopen(saved, sizeof saved, "w");
	CALL(SV_SaveEffects, mem);
	fclose(mem);
	char smokes[512];
	snprintf(smokes, sizeof smokes, "Effects: 2\n"
		"Effect: 2 %d 1.000000: 1.000000 2.000000 3.000000 4.000000 5.000000 6.000000 0.500000 3.000000\n"
		"Effect: 3 %d 0.000000: 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.250000\n",
		CE_FLAMEWALL, CE_WHITE_SMOKE);
	CHECK(!strcmp(saved, smokes));
	sv.Effects[3].ef.Smoke.frame = 0;
	memcpy(before, sv.Effects, sizeof before);
	mem = fmemopen(saved, strlen(saved), "r");
	CALL(SV_LoadEffects, mem);
	fclose(mem);
	CHECK(!memcmp(before, sv.Effects, sizeof before));

	/* A smoke saved before #1173, frame length last, loads as it always
	 * did and the effect after it too: CRLF, blanks, and EOF. */
	static const char *const old_smokes[] = {
		"Effects: 2\r\nEffect: 2 %d 1.0: 1 2 3 4 5 6 0.5\r\nEffect: 3 3 0.0: 1 2 3 4\r\n",
		"Effects: 2\nEffect: 2 %d 1.0: 1 2 3 4 5 6 0.5 \t\n\nEffect: 3 3 0.0: 1 2 3 4\n",
		"Effects: 2\nEffect: 3 3 0.0: 1 2 3 4\nEffect: 2 %d 1.0: 1 2 3 4 5 6 0.5",
	};
	for (size_t i = 0; i < sizeof old_smokes / sizeof old_smokes[0]; ++i) {
		char old[256];
		snprintf(old, sizeof old, old_smokes[i], CE_WHITE_SMOKE);
		directed_reset();
		mem = fmemopen(old, strlen(old), "r");
		CALL(SV_LoadEffects, mem);
		fclose(mem);
		CHECK(sv.Effects[2].type == CE_WHITE_SMOKE && sv.Effects[2].ef.Smoke.velocity[2] == 6 &&
		      sv.Effects[2].ef.Smoke.framelength == 0.5f && sv.Effects[2].ef.Smoke.frame == 0);
		CHECK(sv.Effects[3].type == CE_QUAKE && sv.Effects[3].ef.Quake.radius == 4);
	}

	/* #1173: a repeated index starts from a clear slot: a rain, then an
	 * earthquake, at 5 leave the earthquake alone. */
	{
		char repeat[256];
		snprintf(repeat, sizeof repeat, "Effects: 2\n"
			"Effect: 5 %d 1.0: 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n"
			"Effect: 5 %d 2.0: 1 2 3 4\n", CE_RAIN, CE_QUAKE);
		directed_reset();
		mem = fmemopen(repeat, strlen(repeat), "r");
		CALL(SV_LoadEffects, mem);
		fclose(mem);
		struct EffectT want;
		memset(&want, 0, sizeof want);
		want.type = CE_QUAKE; want.expire_time = 2;
		VectorSet(want.ef.Quake.origin, 1, 2, 3); want.ef.Quake.radius = 4;
		CHECK(!memcmp(&sv.Effects[5], &want, sizeof want));
	}

	logging = 1;
}

/* ------------------------------------------------------------------------ */

static clock_t bench(int side)
{
	logging = 0;
	clock_t total = 0;
	for (int round = 0; round < 300; ++round) {
		rng = 1000 + round;
		finite_mode = 1;
		sv.time = 100;
		sv_ce_scale.value = 1;
		edicts();
		clients();
		for (int i = 0; i < MAX_CLIENTS; ++i) {
			client_t *cl = &svs.clients[i];
			cl->state = cs_spawned;
			SZ_Init(&cl->netchan.message, cl->netchan.message_buf, HWNET_MAX_MSGLEN);
			cl->netchan.message.allowoverflow = true;
		}
		visibility();
		SZ_Init(&sv.multicast, sv.multicast_buf, MAX_MSGLEN);
		SZ_Init(&sv.reliable_datagram, sv.reliable_datagram_buf, MAX_MSGLEN);
		memset(sv.Effects, 0, sizeof sv.Effects);
		static float parms[74][64];
		for (int t = 0; t < 74; ++t) {
			start_parms(t + 1 == CE_FLOOR_EXPLOSION3 ? CE_FLOOR_EXPLOSION : t + 1);
			globals[OFS_PARM0] = t + 1 == CE_FLOOR_EXPLOSION3 ? CE_FLOOR_EXPLOSION : t + 1;
			((int *)globals)[OFS_PARM1] = ESIZE;
			((int *)globals)[OFS_PARM2] = 2 * ESIZE;
			memcpy(parms[t], globals, sizeof globals);
		}
		clock_t start = clock();
		for (int k = 0; k < 40; ++k) {
			for (int t = 0; t < 74; ++t) {
				memcpy(globals, parms[t], sizeof globals);
				CALL(SV_ParseEffect, k & 1 ? NULL : &sv.reliable_datagram);
				SZ_Clear(&sv.reliable_datagram);
			}
			for (int i = 0; i < MAX_EFFECTS; ++i) {
				if (sv.Effects[i].type)
					CALL(SV_SendEffect, &sv.reliable_datagram, i);
				SZ_Clear(&sv.reliable_datagram);
			}
			memset(sv.Effects, 0, sizeof sv.Effects);
			for (int i = 0; i < MAX_CLIENTS; ++i) {
				SZ_Clear(&svs.clients[i].netchan.message);
				SZ_Clear(&svs.clients[i].datagram);
			}
		}
		total += clock() - start;
	}
	logging = 1;
	return total;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "--bench")) {
		clock_t ticks = bench(PRIMARY);
		ticks += bench(PRIMARY);
		printf("%lld\n", (long long)ticks);
		return 0;
	}
#ifdef GENERATE
	const char *env = getenv("HARNESS_FASTMATH");
	fastmath = !env || strcmp(env, "0");
	int cases = 14000;
#else
	if (argc > 1 && !strcmp(argv[1], "--roundtrip")) {
		memset(sv.Effects, 0x5a, sizeof sv.Effects);
		SV_LoadEffects(stdin);
		SV_SaveEffects(stdout);
		int ch;
		while ((ch = fgetc(stdin)) != EOF)
			putchar(ch);
		return ferror(stdin) || ferror(stdout);
	}
	if (argc > 1 && !strcmp(argv[1], "--seeds")) {
		for (int i = 0; i < 9968; ++i) {
			SV_setseed(i);
			float value = SV_seedrand();
			CHECK(fwrite(&value, sizeof value, 1, stdout) == 1);
		}
		return 0;
	}
	int cases = argc > 1 ? atoi(argv[1]) : 14000;
#endif

	/* In children, so the parent's generator and multieffect statics stay
	 * untouched for the cases forked from it. */
	for (int i = 0; i < SIDES; ++i) {
		pid_t pid = fork();
		CHECK(pid >= 0);
		if (!pid) {
			directed(i ? 2 : PRIMARY);
			leave(0);
		}
		int status;
		phase = "directed child";
		CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	}

	struct observation *data = mmap(NULL, SIDES * sizeof *data, PROT_READ | PROT_WRITE,
	                                MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(data != MAP_FAILED);
	setvbuf(stdout, NULL, _IOLBF, 0);
	directed_streams(data);
	for (int i = 0; i < cases; ++i)
		record((uint64_t)i, data);
	munmap(data, SIDES * sizeof *data);
#ifdef GENERATE
	if (fastmath)
		fprintf(stderr, "-ffast-math vs IEEE C: %d of %d NaN fixtures differ; %d of %d finite and %d of %d "
		       "infinity-only fixtures differ%s%s\n", fast_differ[1], fast_cases[1], fast_differ[0],
		       fast_cases[0], fast_differ[2], fast_cases[2], fast_where[1] ? "; last NaN difference in " : "",
		       fast_where[1] ? fast_where[1] : "");

	if (fastmath) {
		static const char *why[8] = {"no NaN in sv.time, sv_ce_scale or a live expire_time",
			"NaN sv.time", "NaN sv_ce_scale", "NaN sv.time and sv_ce_scale", "NaN expire_time",
			"NaN sv.time and expire_time", "NaN sv_ce_scale and expire_time", "all three NaN"};
		for (int k = 0; k < 8; ++k)
			if (fast_why[k])
				fprintf(stderr, "  -ffast-math differences with %s: %d\n", why[k], fast_why[k]);
	}
#endif
	phase = "coverage";
	int missing = 0;
	for (int k = 0; k < C_COUNT; ++k) {
		if (coverage[k] < 20) {
			fprintf(stderr, "coverage: %s reached in only %d cases\n", cover_names[k], coverage[k]);
			missing = 1;
		}
	}
	static const char *what[4] = {"starteffect", "SV_SendEffect", "SV_SaveEffects", "SV_LoadEffects"};
	for (int w = 0; w < 4; ++w)
		for (int t = 1; t <= 74; ++t)
			if (type_floor[w][t] < 5) {
				fprintf(stderr, "coverage: %s saw type %d in only %d cases\n", what[w], t, type_floor[w][t]);
				missing = 1;
			}
	CHECK(!missing);

	fprintf(stderr, "%d effect records (%d fatal), %d children\n", records, fatals, children);
	return ferror(stdout);
}
