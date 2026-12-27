/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Record each send with its BSP answers, edicts and real sizebufs.
 */
#include "quakedef.h"
#include <math.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../sv_user_hw/tests/record.h"

#include "sv_init.c"
/* Both drivers build the same input rows using the separate SV_CalcPHS
 * original (#1136). No multicast implementation is supplied by sv_init.c. */
#define SV_ModelIndex c_SV_ModelIndex
#define SV_FlushSignon c_SV_FlushSignon
#define SV_CreateBaseline c_SV_CreateBaseline
#define SV_GetLevelname c_SV_GetLevelname
#define SV_SaveSpawnparms c_SV_SaveSpawnparms
#define SV_CalcPHS c_SV_CalcPHS
#define SV_SpawnServer c_SV_SpawnServer
#include "../../sv_spawn_hw/tests/original.c"
cvar_t sv_phs;
unsigned int clients_multicast;
sizebuf_t net_message;

enum { ROWS = 65, WIDTH = 12, ENTITY = 300 };
static qmodel_t world;
static mleaf_t leaves[ROWS + 2];	/* one past the world's: see BEYOND_* */
static _Alignas(unsigned int) byte pvs[(ROWS + 1) * WIDTH], phs[(ROWS + 1) * WIDTH];
static int source, destination[MAX_CLIENTS];
static edict_t edicts[ENTITY + 1];
static vec3_t org = {1.0625f, -2.0625f, 3.125f}, dir = {-20.5f, 1.9f, 8.5f};
static vec3_t lo = {-1, -0.0f, 1.5f}, hi = {2, 8, -4};
static vec3_t box = {1.95f, -2.5f, 300.8f}, extent = {8.5f, -1.5f, .0625f};
static const char *phase;
static const char stage_name[] = "stage", datagram_name[] = "datagram", reliable_name[] = "reliable";

#define CHECK(condition) do { if (!(condition)) { \
	fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, phase, #condition); exit(1); \
} } while (0)

enum { LEAF, NUMBER, PRINT, SERVER_ERROR, SYSTEM_ERROR };
struct event {
	int op, arg, staged;
	unsigned mask;
	vec3_t point;
	char text[192];
};
struct output {
	sizebuf_t reliable, datagram;
	byte rbuf[HWNET_MAX_MSGLEN], dbuf[MAX_DATAGRAM];
};
struct observation {
	int count;
	struct event event[96];
	unsigned mask;
	sizebuf_t stage;
	byte data[MAX_MSGLEN];
	struct output out[MAX_CLIENTS];
};
static struct observation *obs;

static void capture(void)
{
	obs->mask = clients_multicast;
	obs->stage = sv.multicast;
	memcpy(obs->data, sv.multicast_buf, sizeof obs->data);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		struct output *o = &obs->out[i];
		o->reliable = cl->netchan.message;
		o->datagram = cl->datagram;
		memcpy(o->rbuf, cl->netchan.message_buf, sizeof o->rbuf);
		memcpy(o->dbuf, cl->datagram_buf, sizeof o->dbuf);
	}
}

static struct event *record(int op, int arg)
{
	CHECK(obs && obs->count < 96);
	struct event *e = &obs->event[obs->count++];
	e->op = op;
	e->arg = arg;
	e->staged = sv.multicast.cursize;
	e->mask = clients_multicast;
	return e;
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	struct event *e = record(PRINT, flags);
	va_list args;
	va_start(args, fmt);
	vsnprintf(e->text, sizeof e->text, fmt, args);
	va_end(args);
}

#define FATAL(fn, kind) void fn(const char *fmt, ...) { \
	struct event *e = record(kind, 0); \
	va_list args; va_start(args, fmt); \
	vsnprintf(e->text, sizeof e->text, fmt, args); va_end(args); \
	capture(); _exit(100 + kind); \
}
FATAL(SV_Error, SERVER_ERROR)
FATAL(Sys_Error, SYSTEM_ERROR)

int NUM_FOR_EDICT(edict_t *ent)
{
	int n = ent - edicts;
	if (obs)
		record(NUMBER, n);
	return n;
}

mleaf_t *Mod_PointInLeaf(vec3_t point, qmodel_t *model)
{
	int leaf = point[0] < 100 ? source : destination[(int)point[0] - 100];
	if (obs) {
		CHECK(model == &world);
		struct event *e = record(LEAF, leaf);
		VectorCopy(point, e->point);
	}
	return leaf < 0 ? NULL : &leaves[leaf];
}
void *Hunk_AllocName(int size, const char *name)
{
	CHECK(size == sizeof pvs);
	CHECK(!strcmp(name, "pvs") || !strcmp(name, "phs"));
	byte *hunk = !strcmp(name, "pvs") ? pvs : phs;
	return memset(hunk, 0, size);	/* like the real hunk */
}

/* 1 <-> 65 <-> 8 <-> 9. The last leaf is both a source and the
 * only way for a listener in leaf 8 to hear a sound from leaf 1. */
byte *Mod_LeafPVS(mleaf_t *leaf, qmodel_t *model)
{
	static byte row[(ROWS + 7) / 8];
	int number = leaf - leaves;
	CHECK(model == &world && number >= 0 && number <= ROWS);
	memset(row, number ? 0 : 255, sizeof row);
	if (number) row[(number - 1) / 8] |= 1 << ((number - 1) % 8);
	if (number == 1 || number == 8) row[8] |= 1;
	if (number == ROWS) row[0] |= 129;
	if (number == 8) row[1] |= 1;
	if (number == 9) row[0] |= 128;
	return row;
}


static void init_buffer(sizebuf_t *buf, byte *data, int size, const char *name, int fill)
{
	memset(data, fill, size);
	*buf = (sizebuf_t){.name = name, .data = data, .maxsize = size, .cursize = 2};
}

#define BIT(n) (1u << (n))
#define VISIBLE (BIT(0) | BIT(7) | BIT(17) | BIT(31))
#define HEARD (BIT(3) | BIT(9) | BIT(31))
#define SPAWNED (VISIBLE | HEARD)

static void setup(void)
{
	static const int leaf[MAX_CLIENTS] = {[0]=1, [3]=8, [7]=9, [9]=32, [17]=65, [31]=-1};
	world.leafs = leaves;
	world.numleafs = ROWS;
	sv.worldmodel = &world;
	sv.pvs = pvs;
	sv.phs = phs;
	memset(pvs, 0, sizeof pvs);
	memset(phs, 0, sizeof phs);
	memset(pvs, 255, WIDTH);
	memset(phs, 255, WIDTH);
	source = 2;
	pvs[2 * WIDTH] = pvs[2 * WIDTH + 1] = pvs[2 * WIDTH + 8] = 1;
	phs[2 * WIDTH] = phs[2 * WIDTH + 3] = 128;
	clients_multicast = 0xdeadbeef;
	init_buffer(&sv.multicast, sv.multicast_buf, MAX_MSGLEN, stage_name, 0x5a);
	sv.multicast.overflowed = true;
	sv_phs.integer = 1;
	memset(sv.sound_precache, 0, sizeof sv.sound_precache);
	sv.sound_precache[0] = "";
	sv.sound_precache[1] = "Bell.wav";
	sv.sound_precache[2] = "bell.wav";
	sv.sound_precache[3] = "bell.wav";
	sv.sound_overflow = false;
	edict_t *ent = &edicts[ENTITY];
	VectorCopy(org, ent->v.origin);
	ent->v.solid = SOLID_BBOX;
	ent->v.mins[0] = -8; ent->v.mins[1] = -2; ent->v.mins[2] = -3;
	ent->v.maxs[0] = 9; ent->v.maxs[1] = 1; ent->v.maxs[2] = 7;
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		client_t *cl = &svs.clients[i];
		cl->state = (SPAWNED & BIT(i)) ? cs_spawned : i % 3;
		cl->spectator = i == 31;
		cl->edict = &edicts[i + 1];
		cl->edict->v.origin[0] = 100 + i;
		cl->edict->v.origin[1] = -i;
		cl->edict->v.origin[2] = 2.25f * i;
		destination[i] = leaf[i];
		init_buffer(&cl->datagram, cl->datagram_buf, MAX_DATAGRAM, datagram_name, 0x20 + i);
		init_buffer(&cl->netchan.message, cl->netchan.message_buf, HWNET_MAX_MSGLEN, reliable_name, 0xa0 + i);
	}
}

enum operation {
	ALL, PHS, PVS, ALL_R, PHS_R, PVS_R, SPECIFIC, SPECIFIC_R, NONE, EMPTY, FULL,
	NULL_SOURCE, SOLID_SOURCE, SUPPRESSED, PREV_ZERO, PREV_ONE, LAST_PREV, LAST_PREV_SET,
	SOLID_ALL, SOLID_PHS, TERMINAL_PVS, TERMINAL_PHS, VIA_TERMINAL, BEYOND_SOURCE, BEYOND_CLIENT,
	STOP, STOP_BSP, UPDATE, UPDATE_BSP, START, VOLUME,
	ATTENUATION, BOTH, OVERRIDE, NO_PHS, BOTH_FLAGS, FIRST, LAST, MISSING, OVERFLOW, GAP,
	UPDATE_EDGE, START_EDGE, NAN_ATT, SOUND_WRAP, SOUND_R_WRAP,
	DIR_SPECIAL, DIR_LIMIT, FLOAT_SPECIAL, BOX_SPECIAL, BOX_LIMIT, RADIUS_LIMIT,
	PARTICLE, PARTICLE2, PARTICLE3, PARTICLE4, RAIN, DG_WRAP, REL_WRAP, STAGE_WRAP,
	BAD_TO, LOW_VOLUME, HIGH_VOLUME, LOW_ATT, HIGH_ATT, LOW_CHAN, HIGH_CHAN,
	INF_ATT, STAGE_FATAL, CLIENT_FATAL, TOO_LARGE, SOUND_R_FATAL
};

static void invoke(enum operation op)
{
	edict_t *ent = &edicts[ENTITY];
	sizebuf_t *dg = &svs.clients[7].datagram, *rel = &svs.clients[7].netchan.message;
	switch (op) {
	case ALL: case PHS: case PVS: case ALL_R: case PHS_R: case PVS_R:
		SV_Multicast(org, (int)op); break;
	case SPECIFIC: case SPECIFIC_R: case NONE:
		SV_MulticastSpecific(op == NONE ? 0 : 0x8000008e, op == SPECIFIC_R); break;
	case EMPTY: case FULL:
		sv.multicast.cursize = op == FULL ? MAX_MSGLEN : 0;
		for (int i = 0; i < MAX_CLIENTS; ++i)
			svs.clients[i].netchan.message.cursize = 0;
		for (int i = 0; i < sv.multicast.cursize; ++i)
			sv.multicast.data[i] = (byte)(i * 37);
		SV_MulticastSpecific(~0u, true); break;
	case NULL_SOURCE: case SOLID_SOURCE: case SUPPRESSED:
		source = op == NULL_SOURCE ? -1 : 0;
		pvs[0] = 127;
		SV_Multicast(org, op == SUPPRESSED ? MULTICAST_ALL : MULTICAST_PVS); break;
	case PREV_ZERO: case PREV_ONE: case LAST_PREV: case LAST_PREV_SET:
		/* #1131: leaf 0 has no bit; the preceding row's last bit no longer counts. */
		destination[0] = 0;
		if (op == LAST_PREV || op == LAST_PREV_SET) {
			source = ROWS;
			for (int i = 1; i < MAX_CLIENTS; ++i)
				svs.clients[i].state = cs_free;
		}
		pvs[source * WIDTH - 1] = op == PREV_ONE || op == LAST_PREV_SET ? 128 : 127;
		SV_Multicast(org, MULTICAST_PVS); break;
	case SOLID_ALL: case SOLID_PHS:
		destination[0] = 0;
		source = 0;
		SV_Multicast(org, op == SOLID_ALL ? MULTICAST_ALL : MULTICAST_PHS); break;
	case TERMINAL_PVS: case TERMINAL_PHS: case VIA_TERMINAL:
		SV_CalcPHS();
		source = op == VIA_TERMINAL ? 1 : ROWS;
		SV_Multicast(org, op == TERMINAL_PVS ? MULTICAST_PVS : MULTICAST_PHS_R); break;
	case BEYOND_SOURCE: case BEYOND_CLIENT: /* No row or bit past leaf ROWS. */
		if (op == BEYOND_SOURCE) source = ROWS + 1;
		else destination[9] = ROWS + 1;
		phs[0] = 127;
		SV_Multicast(org, op == BEYOND_SOURCE ? MULTICAST_PHS : MULTICAST_PVS); break;
	case STOP: case STOP_BSP:
		if (op == STOP_BSP) ent->v.solid = SOLID_BSP;
		SV_StopSound(ent, 6); break;
	case UPDATE: case UPDATE_BSP:
		if (op == UPDATE_BSP) ent->v.solid = SOLID_BSP;
		SV_UpdateSoundPos(ent, 5); break;
	case UPDATE_EDGE: case START_EDGE:
		/* The centre at x=100 maps to leaf 1, not the origin's leaf 2.
		 * On y, summing the bounds in double would round the wire coord to 0. */
		phs[WIDTH] = 1;
		ent->v.origin[0] = 99.5f;
		ent->v.origin[1] = -3.9375f;
		ent->v.mins[1] = -0x1p-22f;
		ent->v.maxs[1] = 8;
		if (op == UPDATE_EDGE)
			SV_UpdateSoundPos(ent, 5);
		else {
			ent->v.solid = SOLID_BSP;
			SV_StartSound(ent, 3, "bell.wav", 255, 1);
		}
		break;
	case START: case VOLUME: case ATTENUATION: case BOTH:
		if (op == BOTH) ent->v.solid = SOLID_BSP;
		SV_StartSound(ent, 3, "bell.wav", op == BOTH || op == VOLUME ? 0 : 255,
		              op == BOTH ? 4 : op == ATTENUATION ? 0.78125f : 1); break;
	case NAN_ATT: case INF_ATT:
		SV_StartSound(ent, 3, "bell.wav", 255, op == NAN_ATT ? NAN : INFINITY);
		break;
	case SOUND_WRAP: case SOUND_R_WRAP: case SOUND_R_FATAL: {
		/* 14 staged bytes plus two bytes already on each client. Client 3
		 * fits exactly, 9 is a byte short, and 7 must be skipped under PHS. */
		client_t *cl = svs.clients;
		sizebuf_t *short_buf;
		if (op == SOUND_WRAP) {
			cl[3].datagram.maxsize = 16;
			cl[7].datagram.maxsize = 2;
			short_buf = &cl[9].datagram;
		} else {
			cl[3].netchan.message.maxsize = 16;
			short_buf = &cl[9].netchan.message;
		}
		short_buf->maxsize = 15;
		short_buf->allowoverflow = op != SOUND_R_FATAL;
		SV_StartSound(ent, op == SOUND_WRAP ? 3 : 11, "bell.wav", 254, 0.999f);
		break;
	}
	case OVERRIDE: case NO_PHS: case BOTH_FLAGS:
		sv_phs.integer = op == OVERRIDE;
		SV_StartSound(ent, op == NO_PHS ? 0 : 15, "bell.wav", 255, 0); break;
	case FIRST: SV_StartSound(ent, 0, "", 255, 1); break;
	case LAST: case MISSING: case OVERFLOW: case GAP:
		for (int i = 4; i < MAX_SOUNDS; ++i) sv.sound_precache[i] = "filler";
		sv.sound_precache[MAX_SOUNDS - 1] = "last.wav";
		if (op == GAP) sv.sound_precache[4] = NULL;
		sv.sound_overflow = op == OVERFLOW || op == LAST;
		SV_StartSound(ent, 7, op == OVERFLOW || op == MISSING ? "absent.wav" : "last.wav", 255, 1);
		break;
	case PARTICLE: SV_StartParticle(org, dir, 0x1234, 257); break;
	case PARTICLE2: SV_StartParticle2(org, lo, hi, 0x1234, 0x56, 257); break;
	case PARTICLE3: SV_StartParticle3(org, box, 0x1234, 0x56, 257); break;
	case PARTICLE4: SV_StartParticle4(org, 254.25f, 0x1234, 0x56, 257); break;
	case DIR_SPECIAL: case DIR_LIMIT: case FLOAT_SPECIAL: case BOX_SPECIAL:
	case BOX_LIMIT: case RADIUS_LIMIT: {
		/* Let the host C casts decide out-of-range results. Straddle 2^31
		 * after direction scaling, but before narrowing box/radius to bytes. */
		vec3_t special = {NAN, INFINITY, -INFINITY};
		vec3_t scaled = {0x1.fffffep26f, 0x1p27f, -0x1.000002p27f};
		vec3_t limit = {0x1.fffffep30f, 0x1p31f, -0x1.000002p31f};
		if (op == DIR_SPECIAL || op == DIR_LIMIT)
			SV_StartParticle(org, op == DIR_SPECIAL ? special : scaled, -1, -2);
		else if (op == FLOAT_SPECIAL)
			SV_StartParticle2(org, special, limit, -1, -2, -3);
		else if (op == RADIUS_LIMIT)
			SV_StartParticle4(org, limit[1], -1, -2, -3);
		else
			SV_StartParticle3(org, op == BOX_SPECIAL ? special : limit, -1, -2, -3);
		break;
	}
	case RAIN: SV_StartRainEffect(org, extent, -90, 450, 0x1234, 0x5678); break;
	case DG_WRAP: case CLIENT_FATAL: case TOO_LARGE:
		dg->allowoverflow = op != CLIENT_FATAL;
		dg->maxsize = op == TOO_LARGE ? 2 : 14;
		SV_StartParticle(org, dir, 1, 2); break;
	case REL_WRAP:
		rel->allowoverflow = true; rel->maxsize = 5;
		SV_StopSound(ent, 1); break;
	case STAGE_WRAP: case STAGE_FATAL:
		sv.multicast.maxsize = 10;
		sv.multicast.allowoverflow = op == STAGE_WRAP;
		SV_StartParticle2(org, lo, hi, 2, 3, 4); break;
	case BAD_TO: SV_Multicast(org, -7); break;
	case LOW_VOLUME: case HIGH_VOLUME: case LOW_ATT: case HIGH_ATT: case LOW_CHAN: case HIGH_CHAN:
		SV_StartSound(ent, op == LOW_CHAN ? -1 : 16, "absent.wav",
		              op == LOW_VOLUME ? -1 : op == HIGH_VOLUME ? 256 : 255,
		              op == LOW_ATT ? -0.25f : op == HIGH_ATT ? 4.125f : 1); break;
	}
}

static void run(enum operation op, int capacity)
{
	memset(obs, 0, sizeof *obs);
	setup();
	if (capacity) {
		sv.multicast.maxsize = capacity;
		sv.multicast.allowoverflow = true;
	}
	if (op < BAD_TO) {
		invoke(op);
		capture();
		return;
	}
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		invoke(op);
		_exit(1);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
	CHECK(WEXITSTATUS(status) == 100 + (op >= STAGE_FATAL ? SYSTEM_ERROR : SERVER_ERROR));
}

static void append_buffer(const sizebuf_t *buf, const char *name, const byte *data)
{
	CHECK(buf->name == name && buf->data == data);
	APPEND(buf->allowoverflow);
	APPEND(buf->overflowed);
	APPEND(buf->maxsize);
	APPEND(buf->cursize);
}

/* C converts exceptional floats to INT_MIN on x86, but saturates on
 * AArch64. Check the native wire byte in the stage and every destination
 * before using one representation in the little-endian fixture. */
static void cast_byte(int offset, byte x86, byte saturating)
{
#if defined(__i386__) || defined(__x86_64__)
	byte native = x86;
#else
	byte native = saturating;
#endif
	CHECK(obs->data[offset] == native);
	obs->data[offset] = x86;
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (!(VISIBLE & BIT(i))) continue;
		byte *p = &obs->out[i].dbuf[2 + offset];
		CHECK(*p == native);
		*p = x86;
	}
}

static void emit(enum operation op, const char *label, int capacity)
{
	phase = label;
	run(op, capacity);
	/* Directions clamp to [-128,127] after conversion. Box dimensions
	 * and radii keep just the low byte. Offset 9 follows prefix/op/xyz. */
	if (op == DIR_SPECIAL) cast_byte(9, 128, 0); /* NaN */
	if (op == DIR_SPECIAL || op == DIR_LIMIT) cast_byte(10, 128, 127);
	if (op == BOX_SPECIAL || op == BOX_LIMIT) cast_byte(10, 0, 255);
	if (op == RADIUS_LIMIT) cast_byte(9, 0, 255);
	begin_record();
	append_bytes(obs->event, obs->count * sizeof obs->event[0]);
	append_buffer(&obs->stage, stage_name, sv.multicast_buf);
	APPEND(obs->data);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		const struct output *o = &obs->out[i];
		const client_t *cl = &svs.clients[i];
		append_buffer(&o->reliable, reliable_name, cl->netchan.message_buf);
		append_buffer(&o->datagram, datagram_name, cl->datagram_buf);
		APPEND(o->rbuf);
		APPEND(o->dbuf);
	}
	printf("%s %s %d %08x %d %016" PRIx64 "\n",
	       capacity ? "stage" : op >= BAD_TO ? "fatal" : "send",
	       label, capacity, obs->mask, obs->count, digest);
}
#define SEND(op) emit(op, #op, 0)

/* Split the staged packet at every byte through exact fit, recording
 * each wrap diagnostic and the suffix delivered to each client. */
static void stage_limits(enum operation op, const char *label, int length)
{
	for (int size = op == PARTICLE2 ? 4 : 2; size <= length; ++size)
		emit(op, label, size);
}

static void packet(unsigned mask, int reliable, const char *data, int length, unsigned wrapped)
{
	CHECK(obs->mask == mask && !obs->stage.cursize && !obs->stage.overflowed);
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		struct output *o = &obs->out[i];
		int n = mask & BIT(i) ? length : 0;
		int offset = wrapped & BIT(i) ? 0 : 2;
		CHECK(o->reliable.cursize == (reliable ? offset + n : 2));
		CHECK(o->datagram.cursize == (reliable ? 2 : offset + n));
		CHECK((reliable ? o->reliable : o->datagram).overflowed == (offset == 0));
		CHECK(!memcmp((reliable ? o->rbuf : o->dbuf) + offset, data, n));
	}
}
#define PACKET(op, mask, rel, data) do { SEND(op); packet(mask, rel, data, sizeof(data) - 1, 0); } while (0)
#define STAGED(op, mask, rel, data) do { \
	stage_limits(op, #op, sizeof(data) - 1); \
	PACKET(op, mask, rel, data); \
} while (0)
#define PREFIX "\x5a\x5a"
#define POS "\x09\x00\xef\xff\x19\x00"
#define CENTER "\x0d\x00\xeb\xff\x29\x00"
#define TAIL "\x34\x12\x01\x56"
#define EDGE_CENTER "\x20\x03\x01\x00\x29\x00"
#define SOUND_PACKET PREFIX "\x06\x63\xc9\xfe\x1f\x02" POS

static void expect_row(const byte *rows, int row, const int *leaf, int n)
{
	byte want[WIDTH] = {0};
	for (int i = 0; i < n; ++i)
		want[(leaf[i] - 1) / 8] |= 1 << ((leaf[i] - 1) % 8);
	CHECK(!memcmp(rows + row * WIDTH, want, WIDTH));
}
#define LEAVES(...) (const int[]){__VA_ARGS__}, (int)(sizeof((int[]){__VA_ARGS__}) / sizeof(int))

/* #1131: one row per world leaf 0..ROWS, and the last leaf's row both
 * exists and takes part in PHS expansion. */
static void phs_rows(void)
{
	static const byte everything[WIDTH] = {255, 255, 255, 255, 255, 255, 255, 255, 1};
	phase = "SV_CalcPHS rows";
	memset(obs, 0, sizeof *obs);
	setup();
	SV_CalcPHS();
	CHECK(!memcmp(pvs, everything, WIDTH) && !memcmp(phs, everything, WIDTH));
	expect_row(pvs, 1, LEAVES(1, 65));
	expect_row(pvs, ROWS, LEAVES(1, 8, 65));
	expect_row(phs, 1, LEAVES(1, 8, 65));
	expect_row(phs, 9, LEAVES(8, 9, 65));
	expect_row(phs, ROWS, LEAVES(1, 8, 9, 65));
	begin_record();
	APPEND(pvs);
	APPEND(phs);
	printf("rows %d %d %016" PRIx64 "\n", ROWS, WIDTH, digest);
}

static void vectors(void)
{
	phs_rows();
	PACKET(ALL, SPAWNED, 0, PREFIX);
	PACKET(PHS, HEARD, 0, PREFIX);
	PACKET(PVS, VISIBLE, 0, PREFIX);
	PACKET(ALL_R, SPAWNED, 1, PREFIX);
	PACKET(PHS_R, HEARD, 1, PREFIX);
	PACKET(PVS_R, VISIBLE, 1, PREFIX);
	PACKET(SPECIFIC, BIT(3) | BIT(7) | BIT(31), 0, PREFIX);
	PACKET(SPECIFIC_R, BIT(3) | BIT(7) | BIT(31), 1, PREFIX);
	PACKET(NONE, 0, 0, PREFIX);
	SEND(EMPTY); SEND(FULL);
	PACKET(NULL_SOURCE, SPAWNED & ~BIT(3), 0, PREFIX);
	PACKET(SOLID_SOURCE, SPAWNED & ~BIT(3), 0, PREFIX);
	PACKET(SUPPRESSED, SPAWNED & ~BIT(3), 0, PREFIX);
	PACKET(PREV_ZERO, VISIBLE, 0, PREFIX);
	PACKET(PREV_ONE, VISIBLE, 0, PREFIX);
	PACKET(LAST_PREV, BIT(0), 0, PREFIX);
	PACKET(LAST_PREV_SET, BIT(0), 0, PREFIX);
	PACKET(SOLID_ALL, SPAWNED, 0, PREFIX);
	PACKET(SOLID_PHS, SPAWNED, 0, PREFIX);
	PACKET(TERMINAL_PVS, BIT(0) | BIT(3) | BIT(17) | BIT(31), 0, PREFIX);
	PACKET(TERMINAL_PHS, SPAWNED & ~BIT(9), 1, PREFIX);
	PACKET(VIA_TERMINAL, BIT(0) | BIT(3) | BIT(17) | BIT(31), 1, PREFIX);
	PACKET(BEYOND_SOURCE, SPAWNED & ~BIT(3), 0, PREFIX);
	PACKET(BEYOND_CLIENT, VISIBLE | BIT(9), 0, PREFIX);
	STAGED(STOP, SPAWNED, 1, PREFIX "\x10\x66\x09");
	PACKET(STOP_BSP, SPAWNED, 1, PREFIX "\x10\x66\x09");
	STAGED(UPDATE, HEARD, 0, PREFIX "\x47\x65\x09" CENTER);
	PACKET(UPDATE_BSP, HEARD, 0, PREFIX "\x47\x65\x09" CENTER);
	PACKET(UPDATE_EDGE, HEARD, 0, PREFIX "\x47\x65\x09" EDGE_CENTER);
	PACKET(START_EDGE, BIT(0) | BIT(31), 0, PREFIX "\x06\x63\x09\x02" EDGE_CENTER);
	PACKET(START, HEARD, 0, PREFIX "\x06\x63\x09\x02" POS);
	PACKET(VOLUME, HEARD, 0, PREFIX "\x06\x63\x89\x00\x02" POS);
	PACKET(ATTENUATION, HEARD, 0, PREFIX "\x06\x63\x49\x19\x02" POS);
	STAGED(BOTH, HEARD, 0, PREFIX "\x06\x63\xc9\x00\x80\x02" CENTER);
	PACKET(NAN_ATT, HEARD, 0, PREFIX "\x06\x63\x49\x00\x02" POS);
	SEND(SOUND_WRAP);
	packet(HEARD, 0, SOUND_PACKET, sizeof SOUND_PACKET - 1, BIT(9));
	SEND(SOUND_R_WRAP);
	packet(SPAWNED, 1, SOUND_PACKET, sizeof SOUND_PACKET - 1, BIT(9));
	SEND(SOUND_R_FATAL);
	CHECK(obs->mask == (BIT(0) | BIT(3) | BIT(7) | BIT(9)));
	CHECK(obs->stage.cursize == sizeof SOUND_PACKET - 1);
	CHECK(!memcmp(obs->data, SOUND_PACKET, sizeof SOUND_PACKET - 1));
	PACKET(OVERRIDE, SPAWNED, 1, PREFIX "\x06\x67\x49\x00\x02" POS);
	PACKET(NO_PHS, SPAWNED, 0, PREFIX "\x06\x60\x49\x00\x02" POS);
	PACKET(BOTH_FLAGS, SPAWNED, 1, PREFIX "\x06\x67\x49\x00\x02" POS);
	PACKET(FIRST, HEARD, 0, PREFIX "\x06\x60\x09\x00" POS);
	PACKET(LAST, HEARD, 0, PREFIX "\x06\x67\x09\xff" POS);
	SEND(MISSING); CHECK(obs->event[0].arg == _PRINT_NORMAL);
	SEND(OVERFLOW); CHECK(obs->event[0].arg == _PRINT_DEVEL);
	SEND(GAP);
	STAGED(PARTICLE, VISIBLE, 0, PREFIX "\x12" POS "\x80\x1e\x7f\x01\x34");
	STAGED(PARTICLE2, VISIBLE, 0, PREFIX "\x3b" POS "\x00\x00\x80\xbf\x00\x00\x00\x80\x00\x00\xc0\x3f"
	       "\x00\x00\x00\x40\x00\x00\x00\x41\x00\x00\x80\xc0" TAIL);
	STAGED(PARTICLE3, VISIBLE, 0, PREFIX "\x3c" POS "\x01\xfe\x2c" TAIL);
	STAGED(PARTICLE4, VISIBLE, 0, PREFIX "\x3d" POS "\xfe" TAIL);
	SEND(DIR_SPECIAL); SEND(DIR_LIMIT); SEND(FLOAT_SPECIAL);
	SEND(BOX_SPECIAL); SEND(BOX_LIMIT); SEND(RADIUS_LIMIT);
	PACKET(RAIN, VISIBLE, 0, PREFIX "\x42" POS "\x44\x00\xf4\xff\x01\x00\xc0\x40\x34\x12\x78\x56");
	SEND(DG_WRAP); SEND(REL_WRAP); SEND(STAGE_WRAP);
	SEND(BAD_TO); SEND(LOW_VOLUME); SEND(HIGH_VOLUME); SEND(LOW_ATT); SEND(HIGH_ATT); SEND(INF_ATT);
	SEND(LOW_CHAN); SEND(HIGH_CHAN); SEND(STAGE_FATAL); SEND(CLIENT_FATAL); SEND(TOO_LARGE);
}

static clock_t bench(void)
{
	setup();
	edict_t *ent = &edicts[ENTITY];
	clock_t start = clock();
	for (int i = 0; i < 60000; ++i) {
		if (!(i % 10)) {
			for (int j = 0; j < MAX_CLIENTS; ++j) {
				svs.clients[j].netchan.message.cursize = 0;
				svs.clients[j].datagram.cursize = 0;
			}
		}
		SV_StartSound(ent, i & 15, "bell.wav", 100, .5f);
		SV_UpdateSoundPos(ent, 3);
		SV_StopSound(ent, 2);
		SV_StartParticle(org, dir, 20, 32);
		SV_StartParticle2(org, lo, hi, 300, 4, 8);
		SV_StartParticle3(org, box, 400, 7, 9);
		SV_StartParticle4(org, 12, 500, 8, 10);
		SV_StartRainEffect(org, extent, -15, 60, 1, 100);
		sv.multicast.cursize = 4;
		SV_MulticastSpecific(0x80000009u, i & 1);
	}
	return clock() - start;
}

#ifdef REPLAY
/* Sweep the entire 65-bit row against every client slot. Report actual
 * writes as well as the exported mask, not just the routing decision. */
static void probe(void)
{
	for (int reliable = 0; reliable <= 1; ++reliable) {
		for (int bit = 0; bit < ROWS; ++bit) {
			for (int base = 0; base < ROWS; base += MAX_CLIENTS) {
				setup();
				byte *row = pvs + source * WIDTH;
				memset(row, 0, WIDTH);
				row[bit / 8] = 1 << (bit % 8);
				for (int i = 0; i < MAX_CLIENTS; ++i) {
					svs.clients[i].state = cs_spawned;
					destination[i] = 1 + (base + i) % ROWS;
				}
				SV_Multicast(org, reliable ? MULTICAST_PVS_R : MULTICAST_PVS);
				unsigned data = 0, rel = 0;
				for (int i = 0; i < MAX_CLIENTS; ++i) {
					client_t *cl = &svs.clients[i];
					if (cl->datagram.cursize == 4) data |= BIT(i);
					if (cl->netchan.message.cursize == 4) rel |= BIT(i);
				}
				printf("%u %u %u\n", clients_multicast, data, rel);
			}
		}
	}
}
#endif

int main(int argc, char **argv)
{
	phase = "shared fixture";
	CHECK(argc == 2);
	if (!strcmp(argv[1], "--batch")) {
		printf("%.9f\n", (double)bench() / CLOCKS_PER_SEC);
		return 0;
	}
#ifdef REPLAY
	if (!strcmp(argv[1], "--probe")) {
		probe();
		return 0;
	}
#endif
	CHECK(!strcmp(argv[1], "--replay"));
	obs = mmap(NULL, sizeof *obs, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(obs != MAP_FAILED);
	vectors();
	munmap(obs, sizeof *obs);
	return 0;
}
