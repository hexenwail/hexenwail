/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * One frame driver, built either for the C fixture audit (GENERATE) or
 * against the release Rust port. Both use the same native engine recorders.
 * The audit additionally checks -ffast-math against IEEE, allowing only
 * NaN fixtures to differ.
 */
#define _GNU_SOURCE
#include "quakedef.h"
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef GENERATE
#define ORIGINAL(f) extern __typeof__(f) c_##f
ORIGINAL(SV_FindModelNumbers);
ORIGINAL(SV_WriteClientdataToMessage);
ORIGINAL(SV_SendClientMessages);
ORIGINAL(SV_SendMessagesToAll);
#define FASTMATH(f) extern __typeof__(f) f_##f
FASTMATH(SV_FindModelNumbers);
FASTMATH(SV_WriteClientdataToMessage);
FASTMATH(SV_SendClientMessages);
FASTMATH(SV_SendMessagesToAll);
#define CALL(f, ...) ((rust) == 2 ? f_##f : c_##f)(__VA_ARGS__)
#ifdef VM_CALLBACKS
#include <setjmp.h>
static jmp_buf cancel;
static int cancelling;
#endif
#else
#define CALL(f, ...) f(__VA_ARGS__)
#endif

server_t sv;
server_static_t svs;
client_t *host_client;
sv_globals_t sv_globals;
int pr_edict_size;
cvar_t dmMode, sv_namedistance;
vec3_t vec3_origin;
sizebuf_t net_message;

#ifdef GENERATE
/* Both C oracles share the slots that the Rust sender owns in replay. */
int sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;
#else
extern int sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;
#endif

/* Two extra float fields past entvars: "gravity" and "maxspeed". */
#define ESIZE ((int)((sizeof (edict_t) + 8 + 15) & ~15))
static byte arena[MAX_EDICTS * ESIZE] __attribute__((aligned(16)));
#define EDICT(n) ((edict_t *)(arena + (size_t)(n) * ESIZE))
#define EXTRA(e) ((float *)((byte *)(e) + sizeof (edict_t)))

/* ------------------------------------------------------------------------ */
/* What one run leaves behind.  The frames[] history is neither read nor     */
/* written by these functions and is 160K per client, so it is skipped.      */

#define LOGMAX (1 << 19)
#define CL_HEAD offsetof (client_t, frames)
#define CL_TAIL offsetof (client_t, download)
struct observation {
	int status, loglen;
	unsigned cover, drew;	/* drew: 1 a NaN, 2 an infinity in the fixture */
	int models[8 + MAX_PLAYER_CLASS];
	double now, before, next_piv;
	size_t ent_bytes;
	ptrdiff_t host;
	sizebuf_t dgram, rel;
	byte dgram_buf[MAX_DATAGRAM], rel_buf[MAX_MSGLEN];
	byte head[MAX_CLIENTS][CL_HEAD];
	byte tail[MAX_CLIENTS][sizeof (client_t) - CL_TAIL];
	byte ents[MAX_EDICTS * ESIZE];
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

enum { L_PRINT = 1, L_BROADCAST, L_DROP, L_FULL, L_INV, L_ENTS, L_FIELD, L_STRING, L_MODEL,
       L_MOVE, L_CANPACKET, L_CANRELIABLE, L_TRANSMIT, L_ERROR, L_SYSERROR };
/* Paths a run reached; the parent requires each to be reached many times. */
enum { C_DATAGRAM_WARN, C_MSG_WARN, C_RELIABLE_DROP, C_PIV, C_SIEGE, C_STAT_LONG, C_CHOKE,
       C_RELIABLE_ONLY, C_FIELD, C_SV_ERROR, C_SYS_ERROR, C_SPEC_TRACK, C_VISIBLE, C_TOO_FAR,
       C_ZOMBIE_SEND, C_FULL_PRECACHE, C_MAX_EDICTS, C_DAMAGE, C_COUNT };
static const char *cover_names[C_COUNT] = {
	"datagram overflow warning", "msg overflow warning", "reliable overflow drop", "PIV check",
	"siege losses", "long stat", "bandwidth choke", "reliable-only transmit", "field present",
	"SV_Error", "Sys_Error", "spectator tracking", "visible pair", "pair past sv_namedistance",
	"zombie send", "precache without terminator", "max edicts", "damage block"
};
static int coverage[C_COUNT];
#define COVER(c) (obs ? (void)(obs->cover |= 1u << (c)) : (void)0)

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

static int client_index(const void *p)
{
	ptrdiff_t d = (const byte *)p - (const byte *)svs.clients;
	return d >= 0 && d < (ptrdiff_t)sizeof svs.clients ? (int)(d / sizeof (client_t)) : -1;
}

static int edict_index(const void *p)
{
	if (!p)
		return -1;
	ptrdiff_t d = (const byte *)p - arena;
	CHECK(d >= 0 && d % ESIZE == 0 && d < (ptrdiff_t)sizeof arena);
	return (int)(d / ESIZE);
}

/* A sizebuf by identity, or by value when it is the send loop's local. */
static void logbuf(const sizebuf_t *b)
{
	int i = client_index(b);
	if (b == &sv.reliable_datagram) logi(-1);
	else if (b == &sv.datagram) logi(-2);
	else if (i >= 0) logi(1000 * i + (int)((const byte *)b - (const byte *)&svs.clients[i]));
	else {
		logi(-3);
		logi(b->allowoverflow); logi(b->overflowed); logi(b->maxsize); logi(b->cursize);
		logw(b->data, b->cursize > 0 && b->cursize <= b->maxsize ? b->cursize : 0);
	}
}

/* Children leave through _exit, which skips libgcov's exit hook, so the
 * coverage build flushes its counters first. */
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

static byte reliable_room[64];

/* Preserve pointer identity without freezing the load address. Every client
 * buffer has exactly one legal backing array, the reliable broadcast two. */
static void normalise(sizebuf_t *buf, byte *data, const char *name)
{
	CHECK(buf->data == data);
	buf->data = (byte *)(uintptr_t)(data == reliable_room ? 2 : 1);
	if (buf->name) {
		CHECK(!strcmp(buf->name, name));
		buf->name = (const char *)1;
	}
}

static void capture(int status)
{
	if (!obs)
		return;
	obs->status = status;
	obs->models[0] = sv_magicmissmodel;
	obs->models[1] = sv_ravenmodel;
	obs->models[2] = sv_raven2model;
	memcpy(&obs->models[8], sv_playermodel, sizeof sv_playermodel);
	obs->now = sv.time;
	obs->next_piv = sv.next_PIV_time;
	obs->host = host_client ? (byte *)host_client - (byte *)svs.clients : -1;
	obs->dgram = sv.datagram;
	obs->rel = sv.reliable_datagram;
	normalise(&obs->dgram, sv.datagram_buf, "sv.datagram");
	normalise(&obs->rel, obs->rel.data == reliable_room ? reliable_room : sv.reliable_datagram_buf,
	          "sv.reliable_datagram");
	memcpy(obs->dgram_buf, sv.datagram_buf, sizeof obs->dgram_buf);
	memcpy(obs->rel_buf, sv.reliable_datagram_buf, sizeof obs->rel_buf);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		/* Only the child is modified here, immediately before _exit. */
		CHECK(cl->edict == EDICT(i + 1));
		cl->edict = NULL;
		normalise(&cl->datagram, cl->datagram_buf, "datagram");
		normalise(&cl->netchan.message, cl->netchan.message_buf, "reliable");
		memcpy(obs->head[i], cl, CL_HEAD);
		memcpy(obs->tail[i], (byte *)cl + CL_TAIL, sizeof obs->tail[i]);
	}
	int n = sv.num_edicts + 1 < MAX_EDICTS ? sv.num_edicts + 1 : MAX_EDICTS;
	obs->ent_bytes = (size_t)n * ESIZE;
	memcpy(obs->ents, arena, obs->ent_bytes);
}

/* ------------------------------------------------------------------------ */
/* The engine around the two senders.                                       */

static edict_t *turn_on_overflow;

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	char text[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(text, sizeof text, fmt, args);
	va_end(args);
	if (turn_on_overflow) {
		CHECK(turn_on_overflow->v.fixangle == -1);
		turn_on_overflow->v.angles[2] = 90;
	}
	if (!strncmp(text, "WARNING: datagram", 17)) COVER(C_DATAGRAM_WARN);
	if (!strncmp(text, "WARNING: msg", 12)) COVER(C_MSG_WARN);
	logi(L_PRINT); logi(flags); logs(text);
}

#define FATAL(fn, kind, cover) void fn(const char *fmt, ...) { \
	char text[1024]; va_list args; va_start(args, fmt); \
	vsnprintf(text, sizeof text, fmt, args); va_end(args); \
	COVER(cover); logi(kind); logs(text); capture(100 + kind); leave(100 + kind); \
}
FATAL(SV_Error, L_ERROR, C_SV_ERROR)
FATAL(Sys_Error, L_SYSERROR, C_SYS_ERROR)

void *Hunk_AllocName(int size, const char *name) { (void)size; (void)name; abort(); }

/* As sv_send.c's: every active client at or below the level gets it. */
void SV_BroadcastPrintf(int level, const char *fmt, ...)
{
	char text[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(text, sizeof text, fmt, args);
	va_end(args);
	logi(L_BROADCAST); logi(level); logs(text);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		if (level < cl->messagelevel || !cl->state)
			continue;
		MSG_WriteByte(&cl->netchan.message, svc_print);
		MSG_WriteByte(&cl->netchan.message, level);
		MSG_WriteString(&cl->netchan.message, text);
	}
}

void SV_DropClient(client_t *drop)
{
#if defined(GENERATE) && defined(VM_CALLBACKS)
	if (cancelling) longjmp(cancel, 1);
#endif
	COVER(C_RELIABLE_DROP);
	logi(L_DROP); logi(client_index(drop)); logi(drop->state);
	MSG_WriteByte(&drop->netchan.message, svc_disconnect);
	drop->state = cs_zombie;
}

void SV_FullClientUpdate(client_t *client, sizebuf_t *buf)
{
	int i = client_index(client);
	logi(L_FULL); logi(i); logbuf(buf);
	MSG_WriteByte(buf, svc_updateuserinfo);
	MSG_WriteByte(buf, i);
	MSG_WriteLong(buf, client->userid);
}

static int inventory_bytes[MAX_CLIENTS], entity_bytes[MAX_CLIENTS];

void SV_WriteInventory(client_t *host_cl, edict_t *ent, sizebuf_t *msg)
{
	int i = client_index(host_cl);
	logi(L_INV); logi(i); logi(edict_index(ent)); logi(client_index(host_client)); logbuf(msg);
	for (int n = 0; n < inventory_bytes[i]; ++n)
		MSG_WriteByte(msg, 0x40 + n + i);
}

void SV_WriteEntitiesToClient(client_t *client, sizebuf_t *msg)
{
	static byte pattern[2 * MAX_DATAGRAM];
	int i = client_index(client);
	logi(L_ENTS); logi(i); logbuf(msg);
	for (int n = 0; n < (int)sizeof pattern; ++n)
		pattern[n] = (byte)(n * 7 + i);
	if (entity_bytes[i])
		SZ_Write(msg, pattern, entity_bytes[i]);
}

static int fields_present;
eval_t *GetEdictFieldValue(edict_t *ed, const char *field)
{
	logi(L_FIELD); logi(edict_index(ed)); logs(field);
	if (!fields_present)
		return NULL;
	COVER(C_FIELD);
	if (!strcmp(field, "gravity"))
		return (eval_t *)&EXTRA(ed)[0];
	if (!strcmp(field, "maxspeed"))
		return (eval_t *)&EXTRA(ed)[1];
	return NULL;
}

static const char *strings[] = {
	"", "models/paladin.mdl", "models/w1.mdl", "models/w2.mdl", "models/late.mdl", "models/missing.mdl"
};
#define NSTRINGS ((int)(sizeof strings / sizeof strings[0]))
const char *PR_GetString(int num)
{
	logi(L_STRING); logi(num);
	return num >= 0 && num < NSTRINGS ? strings[num] : "bad string";
}

/* A stub of SV_ModelIndex, engine/rust/src/sv_spawn_hw.rs (#1136) in hwsv. */
static int model_index(const char *name)
{
	int i;
	logi(L_MODEL); logs(name ? name : "(null)");
	if (!name || !name[0])
		return 0;
	for (i = 0; i < MAX_MODELS && sv.model_precache[i]; i++)
		if (!strcmp(sv.model_precache[i], name))
			return i;
	return -1;
}

int SV_ModelIndex(const char *name)
{
	int i = model_index(name);
#if defined(GENERATE) && defined(VM_CALLBACKS)
	if (i < 0 && cancelling) longjmp(cancel, 2);
#endif
	if (i < 0)
		SV_Error("%s: model %s not precached", "SV_ModelIndex", name);
	return i;
}

#if defined(VM_CALLBACKS) && !defined(GENERATE)
#include "sv_main_hw/tests/vm_fault.h"
extern int SV_TrySendClientMessages(void);
extern int SV_TrySendMessagesToAll(void);
static char model_error[128];

int SV_TryModelIndex(const char *name, int *out)
{
	int i = model_index(name);
	if (i < 0) {
		snprintf(model_error, sizeof model_error, "SV_ModelIndex: model %s not precached", name);
		fault_at(model_error, obs->loglen);
		return 1;
	}
	*out = i;
	return 0;
}
#endif

static unsigned visible[MAX_CLIENTS];
trace_t SV_Move(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *passedict)
{
	trace_t trace;
	int from = edict_index(passedict) - 1, to = -1;
	memset(&trace, 0, sizeof trace);
	for (int j = 0; j < MAX_CLIENTS && to < 0; ++j) {
		edict_t *e = svs.clients[j].edict;
		if (j != from && e->v.origin[0] == end[0] && e->v.origin[1] == end[1] && e->v.origin[2] + 24 == end[2])
			to = j;
	}
	logi(L_MOVE); logw(start, sizeof (vec3_t)); logw(end, sizeof (vec3_t));
	logi(mins == vec3_origin); logi(maxs == vec3_origin); logi(type); logi(from); logi(to);
	logw(&passedict->v.hull, sizeof (float)); logi(client_index(host_client));
	if (from >= 0 && to >= 0 && (visible[from] & (1u << to))) {
		trace.ent = svs.clients[to].edict;
		COVER(C_VISIBLE);
	} else {
		trace.ent = (from + to) & 1 ? NULL : EDICT(0);
	}
	trace.fraction = 0.5f;
	return trace;
}

static int chan_index(const netchan_t *chan)
{
	return client_index((const byte *)chan - offsetof (client_t, netchan));
}

qboolean Netchan_CanPacket(const netchan_t *chan)
{
	logi(L_CANPACKET); logi(chan_index(chan)); logw(&chan->cleartime, sizeof chan->cleartime);
	return chan->cleartime < 10;
}

qboolean Netchan_CanReliable(const netchan_t *chan)
{
	logi(L_CANRELIABLE); logi(chan_index(chan)); logi(chan->reliable_length);
	return !chan->reliable_length && chan->cleartime < 10;
}

/* The reliable staging the real channel does, so later writes land after it. */
qboolean Netchan_Transmit(netchan_t *chan, int length, byte *data)
{
	logi(L_TRANSMIT); logi(chan_index(chan)); logi(length); logi(data != NULL);
	if (data)
		logw(data, length);
	if (!data && !length)
		COVER(C_RELIABLE_ONLY);
	logi(chan->message.cursize); logi(chan->message.overflowed);
	if (!chan->reliable_length && chan->message.cursize) {
		memcpy(chan->reliable_buf, chan->message_buf, chan->message.cursize);
		chan->reliable_length = chan->message.cursize;
		SZ_Clear(&chan->message);
	}
	chan->outgoing_sequence++;
	return true;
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

static const char *special[] = {
	"models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl", "models/assassin.mdl",
	"models/succubus.mdl", "models/ball.mdl", "models/ravproj.mdl", "models/vindsht1.mdl",
};
static float losses[2];

enum flavor { F_RANDOM, F_ALL_SPAWNED, F_OVERFLOWS, F_FATAL, F_MAX_EDICTS, F_SIEGE, F_COUNT };

static void init_buffer(sizebuf_t *b, byte *data, int size, int used, const char *name)
{
	b->data = data;
	b->maxsize = size;
	b->cursize = used;
	b->allowoverflow = true;
	b->overflowed = false;
	b->name = name;
	for (int i = 0; i < used; ++i)
		data[i] = (byte)next();
}

static float frand(float lo, float hi) { return lo + (hi - lo) * (float)(next() % 100001) / 100000.0f; }

static void edict_fields(edict_t *e, int num_edicts)
{
	entvars_t *v = &e->v;
	for (int k = 0; k < 3; ++k) {
		v->origin[k] = (float)(below(9) * 75 - 300) + (chance(20) ? frand(-1, 1) : 0);
		v->angles[k] = PICK(0, 90, -45.5f, 359.9f, 1e6f, NAN);
		v->mins[k] = PICK(-16, -24, 0, -0.5f);
		v->maxs[k] = PICK(16, 32, 0, 7.25f);
	}
	v->effects = PICK(0, 2, 0x80, 0x82, 0x7fffffff, -2, 3e9f, NAN, 6.5f);
	v->wpn_sound = PICK(0, 1, 7);
	v->deadflag = PICK(0, 0, 0, 1, NAN);
	v->hull = PICK(0, 1, 2, 5);
	v->frags = PICK(0, 1, 5, -3, 32767, 1e10f, NAN, 2.5f);
	/* Past the int range C gives INT_MIN, whose low five bits are 0. */
	v->level = PICK(1, 2, 31, 33, -1, NAN, 3e9f, -3e9f, 2147483648.0f, INFINITY, -INFINITY);
	v->weaponmodel = chance(90) ? below(NSTRINGS - 1) : NSTRINGS - 1;
	v->dmg_take = chance(70) ? 0 : PICK(1, 255, 300, -1, NAN, 12.75f);
	v->dmg_save = chance(70) ? 0 : PICK(1, 255, 300, -1, NAN, 3);
	v->dmg_inflictor = below(num_edicts) * ESIZE;
	v->fixangle = chance(70) ? 0 : PICK(1, NAN, -1);
	v->targDist = chance(60) ? 0 : PICK(10.5f, 254.9f, 255, 1e9f, NAN, -3, 0.25f);
	v->targAng = PICK(0, 128, 300, -7, NAN);
	v->targPitch = PICK(0, 64, 255.9f, 1e12f);
	EXTRA(e)[0] = PICK(1, 0.5f, 0, NAN);
	EXTRA(e)[1] = PICK(320, 400, NAN, 0);
}

static int setup(uint64_t s)
{
	enum flavor flavor = (enum flavor)(s % F_COUNT);
	finite_mode = (int)(s / F_COUNT % 3);
	rng = s * 0x2545f4914f6cdd1dull + 1;

	pr_edict_size = ESIZE;
	sv.edicts = EDICT(0);
	sv.num_edicts = flavor == F_MAX_EDICTS ? MAX_EDICTS : MAX_CLIENTS + 1 + below(60);
	if (sv.num_edicts == MAX_EDICTS) COVER(C_MAX_EDICTS);
	/* One past the last edict too, which the cleanup must leave alone. */
	for (int n = 0; n < sv.num_edicts + 1 && n < MAX_EDICTS; ++n)
		edict_fields(EDICT(n), sv.num_edicts);

	int nmodels = flavor == F_FATAL && chance(30) ? 2 + below(4) : 8 + below(20);
	if (chance(10)) {
		/* No terminator; w1.mdl is the last byte stat, late.mdl the first long. */
		nmodels = MAX_MODELS;
		COVER(C_FULL_PRECACHE);
	}
	sv.model_precache[0] = "";
	sv.model_precache[1] = "maps/demo1.bsp";
	for (int i = 2; i < nmodels; ++i)
		sv.model_precache[i] = chance(40) ? special[below(8)] : "models/filler.mdl";
	if (nmodels == MAX_MODELS) {
		sv.model_precache[2] = "models/paladin.mdl";
		sv.model_precache[256] = "models/late.mdl";
		sv.model_precache[255] = "models/w1.mdl";
		sv.model_precache[MAX_MODELS - 1] = "models/w2.mdl";
	} else {
		sv.model_precache[nmodels] = NULL;
		/* Stale names past the terminator must stay unread. */
		sv.model_precache[nmodels + 1] = special[below(8)];
		if (nmodels >= 8) {
			sv.model_precache[2] = "models/paladin.mdl";
			sv.model_precache[nmodels - 3] = "models/late.mdl";
			sv.model_precache[nmodels - 2] = "models/w1.mdl";
			sv.model_precache[nmodels - 1] = "models/w2.mdl";
		}
	}
	/* "models/missing.mdl" is never precached; only F_FATAL asks for it. */
	if (flavor != F_FATAL)
		for (int n = 0; n < sv.num_edicts; ++n)
			if (EDICT(n)->v.weaponmodel == NSTRINGS - 1)
				EDICT(n)->v.weaponmodel = 0;

	sv.time = 100 + below(1000) * 0.25;
	sv.next_PIV_time = sv.time - PICK(0, 0.5f, 0.999f, 1, 1.5f, 50);
	sv_namedistance.value = PICK(600, 600, 300, 0, -1, NAN, INFINITY);
	dmMode.integer = flavor == F_SIEGE ? DM_SIEGE : below(5);
	losses[0] = PICK(0, 3, 300, NAN);
	losses[1] = PICK(0, 9, -1);
	sv_globals.defLosses = chance(70) || flavor == F_SIEGE ? &losses[0] : NULL;
	sv_globals.attLosses = &losses[1];
	if (dmMode.integer == DM_SIEGE && sv_globals.defLosses) COVER(C_SIEGE);
	fields_present = chance(70);

	int tight = flavor == F_OVERFLOWS || chance(10);
	init_buffer(&sv.datagram, sv.datagram_buf, MAX_DATAGRAM, below(100), chance(50) ? "sv.datagram" : NULL);
	sv.datagram.overflowed = chance(15);
	if (tight && chance(50))
		init_buffer(&sv.reliable_datagram, reliable_room, sizeof reliable_room, below(20), NULL);
	else
		init_buffer(&sv.reliable_datagram, sv.reliable_datagram_buf, MAX_MSGLEN, below(60), "sv.reliable_datagram");
	sv.reliable_datagram.allowoverflow = flavor != F_FATAL || chance(50);

	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		edict_t *e = EDICT(i + 1);
		static const int states[] = {cs_free, cs_zombie, cs_connected, cs_spawned, cs_spawned, cs_spawned};
		cl->state = flavor == F_ALL_SPAWNED ? cs_spawned : states[below(6)];
		if (chance(2))
			cl->state = (client_state_t)(chance(50) ? 7 : -1);
		cl->edict = e;
		cl->spectator = chance(15);
		cl->spec_track = chance(70) ? 0 : below(MAX_CLIENTS + 2) - 1;
		if (cl->spectator && cl->spec_track > 0) COVER(C_SPEC_TRACK);
		cl->sendinfo = chance(20);
		cl->send_message = chance(75);
		cl->chokecount = chance(70) ? 0 : (chance(10) ? 0x7fffffff : below(40));
		cl->old_frags = chance(60) && e->v.frags == e->v.frags && fabsf(e->v.frags) < 1e9f
		              ? (int)e->v.frags : below(10) - 2;
		for (int k = 0; k < MAX_CL_STATS; ++k)
			cl->stats[k] = chance(85) ? 0 : (int)next();
		cl->PIV = chance(50) ? 0 : (unsigned)next();
		cl->LastPIV = chance(50) ? cl->PIV : (unsigned)next();
		cl->entgravity = chance(50) ? EXTRA(e)[0] : PICK(1, 0.5f, NAN);
		cl->maxspeed = chance(50) ? EXTRA(e)[1] : PICK(320, NAN);
		cl->playerclass = PICK(1, 2, 5, 6, 0, -1, 0x7ffffff);
		cl->messagelevel = below(4);
		cl->userid = (int)next();
		snprintf(cl->name, sizeof cl->name, chance(90) ? "player%d" : "%%s\n%d\xff long name padding xx", i);
		int msgsize = tight && chance(50) ? 40 + below(40) : HWNET_MAX_MSGLEN;
		init_buffer(&cl->netchan.message, cl->netchan.message_buf, msgsize, below(msgsize < 40 ? msgsize : 40),
		            chance(70) ? NULL : "reliable");
		cl->netchan.message.overflowed = chance(flavor == F_OVERFLOWS ? 40 : 8);
		cl->netchan.message.allowoverflow = flavor != F_FATAL || chance(70);
		int dgsize = tight && chance(30) ? 100 + below(100) : MAX_DATAGRAM;
		init_buffer(&cl->datagram, cl->datagram_buf, dgsize, below(dgsize < 200 ? dgsize : 200), "datagram");
		cl->datagram.overflowed = chance(flavor == F_OVERFLOWS ? 40 : 10);
		cl->netchan.cleartime = PICK(0, 0, 5, 20);
		cl->netchan.reliable_length = chance(70) ? 0 : 7;
		inventory_bytes[i] = below(12);
		entity_bytes[i] = chance(85) ? below(200) : (chance(90) ? 1200 + below(200) : 0);
		if (flavor == F_FATAL && chance(5))
			entity_bytes[i] = MAX_DATAGRAM + 1;
		visible[i] = (unsigned)next();
	}
	return flavor;
}

/* ------------------------------------------------------------------------ */
/* Frame observations */

enum op { OP_SEND, OP_SEND_ALL, OP_MODELS, OP_CLIENTDATA, OP_COUNT };
static int op_of(uint64_t s) { return s % 10 < 6 ? OP_SEND : s % 10 < 8 ? OP_SEND_ALL : s % 10 < 9 ? OP_MODELS : OP_CLIENTDATA; }

static void invoke(int rust, uint64_t s)
{
#if defined(VM_CALLBACKS) && !defined(GENERATE)
	/* Deliver an unprecached model only after the whole sender returned. */
	if (op_of(s) == OP_SEND || op_of(s) == OP_SEND_ALL) {
		if (op_of(s) == OP_SEND ? SV_TrySendClientMessages() : SV_TrySendMessagesToAll())
			SV_Error("%s", model_error);
		return;
	}
#endif
	switch (op_of(s)) {
	case OP_SEND: CALL(SV_SendClientMessages); break;
	case OP_SEND_ALL: CALL(SV_SendMessagesToAll); break;
	case OP_MODELS: CALL(SV_FindModelNumbers); break;
	case OP_CLIENTDATA: {
		client_t *cl = &svs.clients[s / 10 % MAX_CLIENTS];
		sizebuf_t *msg = s / 320 % 2 ? &cl->datagram : &sv.datagram;
		if (cl->edict->v.dmg_take || cl->edict->v.dmg_save) COVER(C_DAMAGE);
		CALL(SV_WriteClientdataToMessage, cl, msg);
		break;
	}
	}
}

/* Coverage the fixture shows before the run, recorded in the child. */
static void pre_cover(void)
{
	if (sv.time - sv.next_PIV_time >= 1) COVER(C_PIV);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		if (cl->state && cl->send_message && cl->netchan.cleartime >= 10 && !cl->netchan.message.overflowed)
			COVER(C_CHOKE);
		if (cl->state == cs_zombie && cl->send_message && cl->netchan.cleartime < 10)
			COVER(C_ZOMBIE_SEND);
		if (cl->state == cs_spawned && cl->edict->v.weaponmodel == 4 && sv.model_precache[256])
			COVER(C_STAT_LONG);
		if (cl->state == cs_spawned && !cl->spectator && sv_namedistance.value == 300)
			COVER(C_TOO_FAR);
		if (cl->state == cs_spawned && (cl->edict->v.dmg_take || cl->edict->v.dmg_save))
			COVER(C_DAMAGE);
	}
}

/* Each case starts from the same parent state, even after fatal exits. */
static void run(int rust, uint64_t s, struct observation *into)
{
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		obs = into;
		memset(obs, 0, offsetof (struct observation, ents));
		setup(s);
		obs->before = sv.next_PIV_time;
		pre_cover();
		invoke(rust, s);
		capture(0);
		leave(0);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid);
	CHECK(WIFEXITED(status));
	CHECK(WEXITSTATUS(status) == into->status);
}

#ifdef GENERATE
/* The first thing two runs left differently, or NULL. */
static const char *differ(const struct observation *a, const struct observation *b)
{
	if (a->status != b->status) return "status";
	if (a->loglen != b->loglen || memcmp(a->log, b->log, a->loglen)) return "engine call log";
	if (memcmp(a->models, b->models, sizeof a->models)) return "model numbers";
	if (memcmp(&a->next_piv, &b->next_piv, sizeof a->next_piv)) return "PIV clock";
	if (a->host != b->host) return "host_client";
	if (memcmp(&a->dgram, &b->dgram, sizeof a->dgram) || memcmp(a->dgram_buf, b->dgram_buf, sizeof a->dgram_buf))
		return "sv.datagram";
	if (memcmp(&a->rel, &b->rel, sizeof a->rel) || memcmp(a->rel_buf, b->rel_buf, sizeof a->rel_buf))
		return "sv.reliable_datagram";
	for (int i = 0; i < MAX_CLIENTS; ++i)
		if (memcmp(a->head[i], b->head[i], sizeof a->head[i]) || memcmp(a->tail[i], b->tail[i], sizeof a->tail[i]))
			return "client fields";
	if (a->ent_bytes != b->ent_bytes || memcmp(a->ents, b->ents, a->ent_bytes)) return "edicts";
	if (a->cover != b->cover) return "coverage bits";
	return NULL;
}

static int fastmath = 1;
static int fast_cases[3], fast_differ[3];	/* by fixture: finite, NaN, infinity without NaN */
#endif

static uint64_t digest(const byte *p, size_t n, uint64_t h)
{
	while (n >= 8) {
		uint64_t w;
		memcpy(&w, p, sizeof w);
		h = (h ^ w) * 0xff51afd7ed558ccdULL;
		h ^= h >> 29;
		n -= 8; p += 8;
	}
	while (n--) h = (h ^ *p++) * 0x100000001b3ULL;
	return h;
}

static void record(uint64_t s, struct observation *c)
{
	seed = s;
	run(0, s, c);
	for (int k = 0; k < C_COUNT; ++k)
		coverage[k] += !!(c->cover & (1u << k));
#ifdef GENERATE
	if (fastmath) {
		run(2, s, c + 1);
		int kind = c->drew & 1 ? 1 : c->drew & 2 ? 2 : 0;
		++fast_cases[kind];
		if (differ(c + 1, c)) {
			++fast_differ[kind];
			phase = "fast-math C on a fixture without NaN";
			CHECK(kind == 1);
		}
	}
	phase = "frame";
#endif
	uint64_t h = digest((const byte *)c, offsetof(struct observation, ents) + c->ent_bytes,
	                    0xcbf29ce484222325ULL);
	h = digest(c->log, c->loglen, h);
	printf("%llu %d %d %016llx", (unsigned long long)s, op_of(s), c->status, (unsigned long long)h);
#ifndef GENERATE
	printf("@%.17g %.17g %.17g", c->now, c->before, c->next_piv);
#endif
	putchar('\n');
}

/* ------------------------------------------------------------------------ */
/* Directed cases: a reading of each path against hand-computed bytes.      */

static void check_map_change(int rust)
{
	phase = "model indices after map change";
	sv.model_precache[0] = "";
	sv.model_precache[1] = "models/paladin.mdl";
	sv.model_precache[2] = "models/ball.mdl";
	sv.model_precache[3] = "models/ravproj.mdl";
	sv.model_precache[4] = "models/vindsht1.mdl";
	sv.model_precache[5] = NULL;
	sv_playermodel[5] = 42; /* The unnamed class isn't part of either scan. */
	CALL(SV_FindModelNumbers);
	CHECK(sv_playermodel[0] == 1 && sv_magicmissmodel == 2 && sv_ravenmodel == 3 && sv_raven2model == 4);
	sv.model_precache[1] = NULL;
	CALL(SV_FindModelNumbers);
	CHECK(sv_playermodel[0] == -1 && sv_magicmissmodel == -1 && sv_ravenmodel == -1 && sv_raven2model == -1);
	CHECK(sv_playermodel[5] == 42);
}

static void directed(int rust, struct observation *pair)
{
	/* One spawned client gets frags, PIV, stats and a datagram. */
	phase = "directed frame";
	obs = &pair[0];
	memset(obs, 0, offsetof (struct observation, ents));
	memset(&svs, 0, sizeof svs);
	memset(arena, 0, (size_t)(MAX_CLIENTS + 2) * ESIZE);
	pr_edict_size = ESIZE;
	sv.edicts = EDICT(0);
	sv.num_edicts = 3;
	sv.model_precache[0] = "";
	sv.model_precache[1] = "models/paladin.mdl";
	sv.model_precache[2] = NULL;
	sv.time = 10;
	sv.next_PIV_time = 9;
	sv_namedistance.value = 600;
	dmMode.integer = 0;
	sv_globals.defLosses = NULL;
	fields_present = 0;
	init_buffer(&sv.datagram, sv.datagram_buf, MAX_DATAGRAM, 0, NULL);
	init_buffer(&sv.reliable_datagram, sv.reliable_datagram_buf, MAX_MSGLEN, 0, NULL);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		cl->edict = EDICT(i + 1);
		init_buffer(&cl->netchan.message, cl->netchan.message_buf, HWNET_MAX_MSGLEN, 0, NULL);
		init_buffer(&cl->datagram, cl->datagram_buf, MAX_DATAGRAM, 0, NULL);
		inventory_bytes[i] = entity_bytes[i] = 0;
	}
	client_t *cl = &svs.clients[0];
	cl->state = cs_spawned;
	cl->send_message = true;
	cl->playerclass = 2;
	cl->chokecount = 3;
	cl->edict->v.frags = 7;
	cl->edict->v.level = 4;
	cl->edict->v.weaponmodel = 1;
	cl->edict->v.effects = 0x83;
	EDICT(2)->v.effects = 2;
	EDICT(2)->v.wpn_sound = 9;
	/* Neither the world nor the first slot beyond num_edicts is transient. */
	EDICT(0)->v.effects = EDICT(3)->v.effects = 0x83;
	EDICT(0)->v.wpn_sound = EDICT(3)->v.wpn_sound = 7;
	CALL(SV_SendClientMessages);
	/* svc_updatedminfo 0 frags.short class<<5|level, then svc_updatestat 2 1 */
	static const byte reliable[] = {svc_updatedminfo, 0, 7, 0, (2 << 5) | 4, svc_updatestat, STAT_WEAPON, 1};
	CHECK(cl->netchan.reliable_length == sizeof reliable && !memcmp(cl->netchan.reliable_buf, reliable, sizeof reliable));
	CHECK(cl->old_frags == 7 && cl->stats[STAT_WEAPON] == 1 && cl->chokecount == 0 && !cl->send_message);
	CHECK(EDICT(1)->v.effects == 0x81 && EDICT(2)->v.effects == 0 && EDICT(2)->v.wpn_sound == 0);
	CHECK(EDICT(0)->v.effects == 0x83 && EDICT(0)->v.wpn_sound == 7);
	CHECK(EDICT(3)->v.effects == 0x83 && EDICT(3)->v.wpn_sound == 7);
	CHECK(sv.next_PIV_time == 11 && host_client == svs.clients + MAX_CLIENTS);
	/* The datagram held the chokecount; the transmit logged it. */
	static const byte transmit[] = {svc_chokecount, 3};
	CHECK(memmem(obs->log, obs->loglen, transmit, sizeof transmit) != NULL);

	/* A hit is consumed once, even when its last coordinate restarts the buffer. */
	phase = "directed damage";
	EDICT(0)->v.origin[0] = 1.25f;
	EDICT(0)->v.mins[1] = -1.5f;
	EDICT(0)->v.maxs[2] = 0.75f;
	for (int flags = 0; flags < 4; ++flags) {
		byte saved = flags & 1 ? 7 : 0, taken = flags & 2 ? 13 : 0;
		const byte expected[] = {svc_damage, saved, taken, 10, 0, 250, 255, 3, 0};
		for (int capacity = 8; capacity <= 9; ++capacity) {
			byte data[9];
			sizebuf_t msg;
			init_buffer(&msg, data, capacity, 0, "damage");
			cl->edict->v.dmg_save = saved;
			cl->edict->v.dmg_take = taken;
			CALL(SV_WriteClientdataToMessage, cl, &msg);
			CHECK(!cl->edict->v.dmg_save && !cl->edict->v.dmg_take);
			int overflow = flags && capacity == 8;
			int length = !flags ? 0 : overflow ? 2 : 9;
			CHECK(msg.overflowed == overflow && msg.cursize == length);
			CHECK(!memcmp(data, expected + (overflow ? 7 : 0), length));
			SZ_Clear(&msg);
			CALL(SV_WriteClientdataToMessage, cl, &msg);
			CHECK(!msg.cursize);
		}
	}
	VectorClear(EDICT(0)->v.origin);
	VectorClear(EDICT(0)->v.mins);
	VectorClear(EDICT(0)->v.maxs);

	phase = "directed setangle";
	cl->edict->v.angles[0] = 90;
	cl->edict->v.angles[1] = -45;
	for (int capacity = 2; capacity <= 4; ++capacity) {
		/* A restart while writing yaw must affect the subsequent roll. */
		const byte expected[] = {svc_setangle, 64, 224, capacity == 2 ? 64 : 128};
		byte data[4];
		sizebuf_t msg;
		init_buffer(&msg, data, capacity, 0, "setangle");
		cl->edict->v.angles[2] = 180;
		turn_on_overflow = capacity == 2 ? cl->edict : NULL;
		cl->edict->v.fixangle = -1;
		CALL(SV_WriteClientdataToMessage, cl, &msg);
		CHECK(!cl->edict->v.fixangle);
		CHECK(msg.overflowed == (capacity < 4));
		CHECK(msg.cursize == (capacity == 4 ? 4 : 4 - capacity));
		CHECK(!memcmp(data, expected + 4 - msg.cursize, msg.cursize));
		SZ_Clear(&msg);
		CALL(SV_WriteClientdataToMessage, cl, &msg);
		CHECK(!msg.cursize);
	}
	VectorClear(cl->edict->v.angles);
	obs = NULL;
}

/* ------------------------------------------------------------------------ */

static clock_t bench(int rust)
{
	logging = 0;
	clock_t total = 0;
	for (int round = 0; round < 3000; ++round) {
		setup(F_ALL_SPAWNED + 6 * (uint64_t)(round % 64));
		sv_namedistance.value = 600;
		sv.next_PIV_time = sv.time - 2;
		for (int i = 0; i < MAX_CLIENTS; ++i) {
			client_t *cl = &svs.clients[i];
			cl->netchan.message.overflowed = cl->datagram.overflowed = false;
			cl->netchan.message.allowoverflow = true;
			cl->netchan.cleartime = 0;
			cl->edict->v.weaponmodel = 1;
			entity_bytes[i] = 100;
			cl->netchan.message.maxsize = HWNET_MAX_MSGLEN;
			cl->datagram.maxsize = MAX_DATAGRAM;
		}
		init_buffer(&sv.reliable_datagram, sv.reliable_datagram_buf, MAX_MSGLEN, 0, NULL);
		clock_t start = clock();
		for (int k = 0; k < 10; ++k) {
			sv.next_PIV_time = sv.time - 2;
			CALL(SV_SendMessagesToAll);
			for (int i = 0; i < MAX_CLIENTS; ++i) {
				svs.clients[i].netchan.reliable_length = 0;
				SZ_Clear(&svs.clients[i].netchan.message);
				SZ_Clear(&svs.clients[i].datagram);
			}
		}
		total += clock() - start;
	}
	logging = 1;
	return total;
}

#ifdef VM_CALLBACKS
#ifndef GENERATE
int SV_TryDropClient(client_t *cl)
{
	if (fault_at("overflow disconnect", obs ? obs->loglen : 0))
		return 1;
	SV_DropClient(cl);
	return 0;
}
#endif

/* The seeded cases inherit the directed frame's buffer tails, including
 * the two cancelled sends in callback builds. In the audit, stop the C
 * sender at those same callbacks. Only Rust has a disposition to verify. */
static void cancelled_send(int which)
{
#ifdef GENERATE
	cancelling = 1;
	int stop = setjmp(cancel);
	if (!stop) c_SV_SendMessagesToAll();
	CHECK(stop == which);
	cancelling = 0;
#else
	fault_target = which == 1 ? "overflow disconnect" : "SV_ModelIndex: model models/missing.mdl not precached";
	int status = SV_TrySendMessagesToAll();
	check_cancelled(status, obs->loglen);
#endif
}

static void check_failures(struct observation *pair)
{
	/* Reuse directed()'s spawned client. A failed drop must neither send
	 * the disconnect nor perform normal end-of-frame entity cleanup. */
	obs = pair;
	client_t *cl = svs.clients;
	cl->netchan.message.overflowed = true;
	cl->netchan.cleartime = 42;
	EDICT(2)->v.wpn_sound = 9;
	cancelled_send(1);
	CHECK(cl->netchan.cleartime == 42 && EDICT(2)->v.wpn_sound == 9);

	/* A weapon lookup happens after datagram assembly but before sending
	 * any stats, transmitting the datagram or clearing transient effects. */
	cl->netchan.cleartime = 0;
	cl->netchan.reliable_length = 0;
	cl->edict->v.weaponmodel = 5;
	cl->stats[STAT_WEAPON] = 42;
	MSG_WriteByte(&cl->datagram, 7);
	cancelled_send(2);
	CHECK(!cl->datagram.cursize && cl->stats[STAT_WEAPON] == 42 && EDICT(2)->v.wpn_sound == 9);
	obs = NULL;
}
#endif

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "bench")) {
		printf("%.9f\n", (double)bench(0) / CLOCKS_PER_SEC);
		return 0;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	int cases = argc > 1 ? atoi(argv[1]) : 10000;
#ifdef GENERATE
	const char *env = getenv("HARNESS_FASTMATH");
	fastmath = !env || strcmp(env, "0");
#endif
	struct observation *pair = mmap(NULL, 2 * sizeof *pair, PROT_READ | PROT_WRITE,
	                                MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(pair != MAP_FAILED);

	directed(0, pair);
#ifdef VM_CALLBACKS
	check_failures(pair);
#endif
	for (int i = 0; i < cases; ++i)
		record((uint64_t)i, pair);
	munmap(pair, 2 * sizeof *pair);
	check_map_change(0);
#ifdef GENERATE
	if (fastmath)
		fprintf(stderr, "-ffast-math C vs IEEE: %d of %d NaN fixtures differ; %d of %d finite and %d of %d "
		       "infinity-only fixtures differ\n", fast_differ[1], fast_cases[1], fast_differ[0],
		       fast_cases[0], fast_differ[2], fast_cases[2]);
#endif

	int missing = 0;
	for (int k = 0; k < C_COUNT; ++k) {
		if (coverage[k] < 20) {
			fprintf(stderr, "coverage: %s reached in only %d pairs\n", cover_names[k], coverage[k]);
			missing = 1;
		}
	}
	phase = "coverage";
	CHECK(!missing);
	return 0;
}
