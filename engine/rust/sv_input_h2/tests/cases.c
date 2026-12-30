/* SPDX-License-Identifier: GPL-2.0-or-later
 * Real message codec, common.c and target layouts. Only the network queue
 * and actions of engine callbacks are scripted. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include <time.h>
#include <inttypes.h>

void SV_RunClients(void);

#ifdef ORIGINAL_STORAGE
#include "../../sv_user_h2/tests/storage.h"
#else
extern cvar_t cl_rollspeed, cl_rollangle;
#endif
#ifndef SERVERONLY
cvar_t cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t cl_rollangle = {"cl_rollangle", "2.0", CVAR_ARCHIVE};
#endif

static int cases;
#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "input case %d %s:%d: %s\n", cases, __func__, __LINE__, #x); exit(1); \
} } while (0)

enum { SLOTS = 4, PACKETS = 8, CAPACITY = 2304, EVENTS = 64 };
static client_t clients[SLOTS];
static edict_t players[SLOTS];
static qsocket_t sockets[SLOTS];
static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
server_t sv;
server_static_t svs;
client_t *host_client;
int sv_protocol;
qboolean sv_protocol_userset, isDedicated;
sizebuf_t net_message;

static struct {
	int slot, result;
	sizebuf_t buf;
	byte bytes[CAPACITY];
} queue[PACKETS];
static int queued, next_packet, timing;
static int protocol, js, count, inactive, unspawned, paused, destination;

/* Capture intermediate state too: for example a bad suffix must not apply
 * the first move before either diagnostic, even if drop resets the client. */
typedef struct {
	char kind;
	int arg, cursor, bad, packet, paused, protocol, userset, js;
	int client, player;
	int active, spawned, pings, frame, sequence;
	float times[NUM_PING_TIMES];
	usercmd_t cmd;
	entvars_t vars;
	char text[CAPACITY];
} event_t;
static event_t logbook[EVENTS];
static int logged;

/* Preserve null and one-past identities, never freeze process addresses. */
static int client_slot(void)
{
	if (!host_client) return -1;
	for (int i = 0; i <= SLOTS; i++) if (host_client == clients + i) return i;
	abort();
}

static int player_slot(void)
{
	if (!sv_player) return -1;
	for (int i = 0; i < SLOTS; i++) if (sv_player == players + i) return i;
	abort();
}

static event_t *record(char kind, int arg)
{
	CHECK(logged < EVENTS);
	event_t *e = &logbook[logged++];
	memset(e, 0, sizeof(*e));
	e->kind = kind;
	e->arg = arg;
	e->cursor = msg_readcount;
	e->bad = msg_badread;
	e->packet = next_packet;
	e->client = client_slot();
	e->player = player_slot();
	e->paused = sv.paused;
	e->protocol = sv_protocol;
	e->userset = sv_protocol_userset;
	e->js = svs.js_protocol19;
	if (host_client && host_client < clients + SLOTS) {
		e->active = host_client->active;
		e->spawned = host_client->spawned;
		e->pings = host_client->num_pings;
		e->frame = host_client->last_frame;
		e->sequence = host_client->last_sequence;
		memcpy(e->times, host_client->ping_times, sizeof(e->times));
		memcpy(&e->cmd, &host_client->cmd, sizeof(e->cmd));
		memcpy(&e->vars, &host_client->edict->v, sizeof(e->vars));
	}
	return e;
}

static int events(char kind)
{
	int n = 0;
	for (int i = 0; i < logged; i++) n += logbook[i].kind == kind;
	return n;
}

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
	abort();
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(record('P', flags)->text, CAPACITY, fmt, ap);
	va_end(ap);
}

void SV_ClientPrintf(unsigned unused, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(record('R', unused)->text, CAPACITY, fmt, ap);
	va_end(ap);
}

void Cvar_RegisterVariable(cvar_t *var)
{
	CHECK(var == &cl_rollspeed || var == &cl_rollangle);
	record('V', var == &cl_rollangle);
}

#ifndef SERVERONLY
keydest_t Key_GetDest(void)
{
	if (!timing) record('K', destination);
	return destination;
}
#endif

int NET_GetMessage(qsocket_t *sock)
{
	int result = 0;
	if (!timing) CHECK(sock == host_client->netconnection);
	if (next_packet < queued && sock == &sockets[queue[next_packet].slot]) {
		result = queue[next_packet].result;
		if (result > 0) net_message = queue[next_packet].buf;
		next_packet++;
	}
	if (!timing) record('N', result);
	return result;
}

void Cmd_ExecuteString(const char *s, cmd_source_t src)
{
	CHECK(src == src_client);
	strcpy(record('C', src)->text, s);
	if (!strcmp(s, "kick self")) host_client->active = false;
	if (!strcmp(s, "pause")) sv.paused = !sv.paused;
	if (!strcmp(s, "begin")) host_client->spawned = true;
}

void SV_DropClient(qboolean crash)
{
	record('D', crash);
	host_client->active = false;
}

#ifdef VM_CALLBACKS
#include "vm_disposition.h"
extern int SV_TryRunClients(void);
static char cancel;
static const char *reason;

int Cmd_TryExecuteString(const char *s, cmd_source_t src)
{
	Cmd_ExecuteString(s, src);
	if (cancel == 'C' && !strcmp(s, "spawn")) {
		reason = "ClientConnect";
		return 1;
	}
	return 0;
}

int SV_TryDropClient(qboolean crash)
{
	if (cancel == 'D') {
		record('D', crash);
		reason = "ClientDisconnect";
		return 1;
	}
	SV_DropClient(crash);
	return 0;
}
#endif

void SV_ClientThink(void)
{
	if (!timing) record('T', 0);
}

static void setup(int p, int opt)
{
	protocol = p;
	js = opt;
	queued = inactive = unspawned = paused = destination = 0;
	count = 1;
}

static sizebuf_t *packet(int slot, int result)
{
	CHECK(queued < PACKETS);
	int i = queued++;
	queue[i].slot = slot;
	queue[i].result = result;
	queue[i].buf = (sizebuf_t){ .data = queue[i].bytes, .maxsize = CAPACITY };
	return &queue[i].buf;
}

static void reset(void)
{
	logged = next_packet = 0;
	msg_readcount = 13;
	msg_badread = true;
	memset(&net_message, 0, sizeof(net_message));
	memset(clients, 0, sizeof(clients));
	memset(players, 0, sizeof(players));
	sv.time = 432.123456789;
	sv.paused = paused;
	svs.clients = clients;
	svs.maxclients = count;
	svs.js_protocol19 = js;
	sv_protocol = protocol;
	sv_protocol_userset = false;
	host_client = NULL;
	sv_player = NULL;
	for (int i = 0; i < count; i++) {
		client_t *c = &clients[i];
		c->active = !(inactive & (1 << i));
		c->spawned = !(unspawned & (1 << i));
		c->netconnection = &sockets[i];
		c->edict = &players[i];
		snprintf(c->name, sizeof(c->name), "peer%d", i);
		c->num_pings = NUM_PING_TIMES - 1;
		c->edict->v.flags2 = FL2_CROUCHED + 33.5f;
		c->edict->v.impulse = 77;
		memset(&c->cmd, 0x55, sizeof(c->cmd));
	}
}

/* Fold complete ordered traces. All snapshots are zeroed before use. Large
 * unchanged regions of each client are guarded bytewise rather than hashed. */
#define SEED UINT64_C(14695981039346656037)
static uint64_t digest = SEED;
static int callbacks;

static void fold(const void *data, size_t length)
{
	const byte *p = data;
	while (length--) digest = (digest ^ *p++) * UINT64_C(1099511628211);
}

static void emit(const char *kind)
{
	printf("%s %d %d %016" PRIx64 "\n", kind, cases, callbacks, digest);
	digest = SEED;
	callbacks = 0;
}

static void capture(void (*run)(void))
{
	static client_t before[SLOTS];
	cases++;
	reset();
	memcpy(before, clients, sizeof(before));
	server_static_t saved;
	memcpy(&saved, &svs, sizeof(saved));
	for (int i = 0; i < queued; i++) {
		int header[] = {queue[i].slot, queue[i].result, queue[i].buf.cursize};
		fold(header, sizeof(header));
		fold(queue[i].bytes, queue[i].buf.cursize);
	}
	run();
	callbacks += logged;
	fold(logbook, logged * sizeof(event_t));
	int state[] = {logged, client_slot(), player_slot(), sv_protocol, sv_protocol_userset,
		sv.paused, svs.js_protocol19, msg_badread, msg_readcount, next_packet};
	fold(state, sizeof(state));
	saved.js_protocol19 = svs.js_protocol19;
	CHECK(!memcmp(&saved, &svs, sizeof(saved)));
	for (int i = 0; i < count; i++) {
		client_t *c = &clients[i];
		int fields[] = {c->active, c->spawned, c->num_pings, c->last_frame, c->last_sequence};
		fold(fields, sizeof(fields));
		fold(&c->cmd, sizeof(c->cmd));
		fold(c->ping_times, sizeof(c->ping_times));
		before[i].active = c->active;
		before[i].spawned = c->spawned;
		before[i].num_pings = c->num_pings;
		before[i].last_frame = c->last_frame;
		before[i].last_sequence = c->last_sequence;
		memcpy(&before[i].cmd, &c->cmd, sizeof(c->cmd));
		memcpy(before[i].ping_times, c->ping_times, sizeof(c->ping_times));
	}
	CHECK(!memcmp(before, clients, sizeof(clients)));
	fold(players, sizeof(players));
	static const sizebuf_t empty;
	const sizebuf_t *last = &empty;
	for (int i = 0; i < queued; i++) {
		if (i < next_packet && queue[i].result > 0) last = &queue[i].buf;
		fold(queue[i].bytes, queue[i].buf.cursize);
	}
	CHECK(!memcmp(&net_message, last, sizeof(net_message)));
}

static void check(const char *kind)
{
	capture(SV_RunClients);
	emit(kind);
}

static void init_cases(void)
{
	static char *args[] = { "server", "-protocol", "21", "-jsprotocol19" };
	parms.argv = args;
	for (int dedicated = 0; dedicated < 2; dedicated++) {
		isDedicated = dedicated;
		for (int opt = 0; opt < 2; opt++) {
			setup(21, !opt);
			parms.argc = 3 + opt;
			capture(SV_UserInit);
			emit("init");
			CHECK(svs.js_protocol19 == opt && sv_protocol_userset == opt);
			CHECK(sv_protocol == (opt ? 19 : 21));
#ifdef SERVERONLY
			CHECK(logged == 2);
#else
			CHECK(logged == 2 * dedicated);
#endif
			if (logged) CHECK(logbook[0].arg == 0 && logbook[1].arg == 1);
		}
	}
	isDedicated = false;
}

static void command(sizebuf_t *b, const char *s)
{
	MSG_WriteByte(b, clc_stringcmd);
	MSG_WriteString(b, s);
}

#ifdef VM_CALLBACKS
static void cancelled_input(char kind, const char *expected)
{
	setup(19, 0);
	count = 2;
	sizebuf_t *first = packet(0, 1);
	if (kind == 'C') {
		command(first, "spawn");
		command(first, "begin");
	} else {
		MSG_WriteByte(first, clc_disconnect);
	}
	command(packet(1, 1), "kill");
	reset();
	cancel = kind;
	reason = NULL;
	CHECK(SV_TryRunClients() != 0);
	CHECK(reason && !strcmp(reason, expected));
	CHECK(logged == 2 && logbook[0].kind == 'N' && logbook[1].kind == kind);
	CHECK(host_client == clients && next_packet == 1);
	if (kind == 'C') CHECK(!strcmp(logbook[1].text, "spawn"));
	VM_CheckDisposition(reason);
	cancel = 0;
}
#endif

static void policy(void)
{
	static const char *const allowed[] = {
		"status", "god", "notarget", "fly", "name", "playerclass", "noclip", "setpos",
		"say", "say_team", "tell", "color", "kill", "pause", "spawn", "begin", "prespawn",
		"kick", "ping", "give", "ban", "StAtUs extra", "BANana", "GoDmode", "SaY;xyz",
		"playerclass\xff", "tell me 100%"
	};
	static const char *const denied[] = {
		"", " centerprint", "centerprint", "logprint", "exec autoexec.cfg", "quit", "map",
		"sv_protocol", " playerclass", "sta", "playeRclas", "pi", "sa", "\xffsay"
	};
	for (int pass = 0; pass < 2; pass++) {
		int n = pass ? sizeof(allowed)/sizeof(*allowed) : sizeof(denied)/sizeof(*denied);
		for (int i = 0; i < n; i++) {
			setup(19, 0);
			const char *s = pass ? allowed[i] : denied[i];
			command(packet(0, 1), s);
			check("policy");
			CHECK(events('C') == pass && events('P') == !pass);
		}
	}
	char longcmd[2050];
	memset(longcmd, 'a', sizeof(longcmd));
	memcpy(longcmd, "say ", 4);
	for (int i = 2049; i >= 2046; i--) {
		longcmd[i] = 0;
		setup(19, 1);
		command(packet(0, 2), longcmd);
		check("long");
	}
}

static void move_cmd(sizebuf_t *b, int wide, int forward, int bits, int impulse)
{
	MSG_WriteByte(b, clc_move);
	MSG_WriteFloat(b, 1.25f);
	if (wide) {
		MSG_WriteFloat(b, 45.25f);
		MSG_WriteFloat(b, 90.5f);
		MSG_WriteFloat(b, -45.75f);
	} else {
		MSG_WriteAngle(b, 45);
		MSG_WriteAngle(b, 90);
		MSG_WriteAngle(b, -45);
	}
	MSG_WriteShort(b, forward);
	MSG_WriteShort(b, -32768);
	MSG_WriteShort(b, 32767);
	MSG_WriteByte(b, bits);
	MSG_WriteByte(b, impulse);
	MSG_WriteByte(b, 201);
}

static void frame(sizebuf_t *b)
{
	MSG_WriteByte(b, clc_frame);
	MSG_WriteByte(b, 7);
	MSG_WriteByte(b, 255);
}

static void streams(void)
{
	/* Independent wire bytes: clc_frame, clc_move, clc_stringcmd and
	 * another clc_frame. Neither a shared codec change nor an opcode
	 * renumbering should let both decoders accept a different packet. */
	static const byte native[] = {
		6, 7, 255, 3, 0, 0, 0xa0, 0x3f, 0x20, 0x40, 0xe0,
		0x40, 1, 0, 0x80, 255, 0x7f, 3, 17, 201,
		4, 'p', 'i', 'n', 'g', 0, 6, 7, 255,
	};
	static const byte js19[] = {
		6, 7, 255, 3, 0, 0, 0xa0, 0x3f,
		0, 0, 0x35, 0x42, 0, 0, 0xb5, 0x42, 0, 0, 0x37, 0xc2,
		0x40, 1, 0, 0x80, 255, 0x7f, 3, 17, 201,
		4, 'p', 'i', 'n', 'g', 0, 6, 7, 255,
	};
	static const int protocols[] = { 18, 19, 20, 21, 100 };
	for (int opt = 0; opt < 2; opt++) {
		for (int bits = 0; bits < 8; bits++) {
			setup(19, opt);
			sizebuf_t *moves = packet(0, 1);
			move_cmd(moves, opt, 0, bits ^ 7, 31);
			move_cmd(moves, opt, 0, bits, 0);
			check("buttons");
			CHECK(players[0].v.button0 == !!(bits & 1));
			CHECK(players[0].v.button2 == !!(bits & 2));
			CHECK(players[0].v.flags2 == 33 + ((bits & 4) ? FL2_CROUCHED : 0));
			CHECK(players[0].v.impulse == 31);
		}
		for (int i = 0; i < 5; i++) {
			setup(protocols[i], opt);
			sizebuf_t *b = packet(0, 2);
			frame(b);
			move_cmd(b, opt && protocol == 19, 320, 3, 17);
			command(b, "ping");
			frame(b); /* nine legitimate suffix bytes, just like a float move */
			int end = b->cursize;
			if (opt && protocol == 19)
				CHECK(end == sizeof(js19) && !memcmp(b->data, js19, sizeof(js19)));
			else
				CHECK(end == sizeof(native) && !memcmp(b->data, native, sizeof(native)));
			for (int cut = 0; cut <= end; cut++) {
				b->cursize = cut;
				capture(SV_RunClients);
			}
			emit("cut");
			CHECK(events('C') == 1 && events('T') == 1 && clients[0].cmd.forwardmove == 320);
		}
		for (int op = 0; op < 256; op++) {
			setup(19, opt);
			sizebuf_t *b = packet(0, 1);
			MSG_WriteByte(b, op);
			capture(SV_RunClients);
			SZ_Clear(b);
			move_cmd(b, opt, -320, 7, 0);
			MSG_WriteByte(b, op);
			capture(SV_RunClients);
			if (op % 16 == 15) emit("opcode");
		}
		setup(19, opt);
		sizebuf_t *b = packet(0, 1);
		move_cmd(b, opt, 320, 0, 17);
		MSG_WriteByte(b, clc_nop);
		MSG_WriteByte(b, clc_inv_select);
		MSG_WriteByte(b, 255);
		command(b, "ping");
		move_cmd(b, opt, -42, 255, 0);
		int end = b->cursize;
		for (int cut = 1; cut <= end; cut++) {
			b->cursize = cut;
			capture(SV_RunClients);
			if (events('R')) CHECK(!events('C') && clients[0].num_pings == NUM_PING_TIMES - 1);
		}
		emit("stream");
		CHECK(players[0].v.impulse == 17 && players[0].v.inventory == 255);
		CHECK(clients[0].num_pings == NUM_PING_TIMES + 1);
		MSG_WriteByte(b, clc_disconnect);
		check("disconnect");
		MSG_WriteByte(b, clc_bad);
		check("disconnect");
		CHECK(events('R') == 1 && !events('C'));
		for (int fwd = 257; fwd <= 320; fwd += 63) {
			setup(19, opt);
			move_cmd(packet(0, 2), !opt, fwd, 3, 17);
			check("mismatch");
			CHECK(events('R') == 1 && events('D') == 1);
		}
	}
	static const float angles[] = { NAN, INFINITY, -INFINITY, -0.0f, 360.f*32767, 360.f*32767+1, -1e35f };
	for (int axis = 0; axis < 3; axis++) {
		for (size_t i = 0; i < sizeof(angles)/sizeof(*angles); i++) {
			setup(19, 1);
			sizebuf_t *b = packet(0, 1);
			move_cmd(b, 1, 10, 4, 0);
			int end = b->cursize;
			b->cursize = 5 + 4*axis;
			MSG_WriteFloat(b, angles[i]);
			b->cursize = end;
			check("angle");
			CHECK(events('D') == !isfinite(angles[i]));
		}
	}
}

static void scheduling(void)
{
	setup(19, 0);
	count = 0;
	check("schedule");
	for (int mode = 0; mode < 16; mode++) {
		setup(19, 0);
		paused = mode & 1;
		destination = (mode & 2) ? 4 : 0;
		count = (mode & 4) ? 2 : 1;
		unspawned = (mode & 8) ? 1 : 0;
		move_cmd(packet(0, 2), 0, 7, 1, 1);
		check("schedule");
		int thinking = paused ? 0 : count - unspawned;
#ifndef SERVERONLY
		if (count == 1 && destination == key_menu) thinking = 0;
#endif
		CHECK(events('T') == thinking);
	}
	setup(19, 0);
	count = SLOTS;
	inactive = 2;
	unspawned = 4;
	packet(0, -1);
	command(packet(2, 1), "begin");
	command(packet(2, 2), "pause");
	command(packet(3, 1), "kick self");
	command(&queue[queued-1].buf, "ping");
	check("schedule");
	CHECK(events('D') == 2 && events('C') == 3 && !events('T'));
	setup(19, 1);
	MSG_WriteByte(packet(0, 1), 255);
	move_cmd(packet(0, 2), 1, 7, 5, 3);
	move_cmd(packet(0, 1), 1, 22, 5, 3);
	queue[2].buf.cursize--;
	check("schedule");
	CHECK(events('R') == 1 && clients[0].cmd.forwardmove == 7);
}

static double bench(void)
{
	setup(19, 0);
	for (int opt = 0; opt < 2; opt++) {
		sizebuf_t *b = packet(0, 2);
		frame(b);
		move_cmd(b, opt, -42, 5, 0);
		MSG_WriteByte(b, clc_nop);
	}
	reset();
	timing = 1;
	clock_t start = clock();
	for (int i = 0; i < 300000; i++) {
		next_packet = svs.js_protocol19 = i & 1;
		queued = next_packet + 1;
		SV_RunClients();
	}
	double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
	timing = 0;
	CHECK(clients[0].num_pings == NUM_PING_TIMES - 1 + 300000);
	return elapsed;
}

static void buttons(void)
{
	for (int wide = 0; wide <= 1; wide++) {
		for (int bits = 0; bits <= 255; bits++) {
			setup(19, wide);
			move_cmd(packet(0, 1), wide, bits - 128, bits, bits);
			reset();
			SV_RunClients();
			const entvars_t *v = &players[0].v;
			const usercmd_t *cmd = &clients[0].cmd;
			printf("%d %d %g %g %d %g %g %g %g\n", wide, bits, v->button0,
				v->button2, !!((int)v->flags2 & FL2_CROUCHED), v->impulse,
				cmd->forwardmove, cmd->sidemove, cmd->upmove);
		}
	}
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--bench")) {
		double total = 0;
		for (int i = 0; i < 3; i++) total += bench();
		printf("%.9f\n", total);
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "--buttons")) {
		buttons();
		return 0;
	}
	if (argc != 1) return 2;
	init_cases();
	policy();
	streams();
	scheduling();
#ifdef VM_CALLBACKS
	cancelled_input('C', "ClientConnect");
	cancelled_input('D', "ClientDisconnect");
#endif
	return 0;
}
