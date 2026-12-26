/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native caller for the C extraction (generation) or Rust (replay). No network
 * or wall clock is involved. The CPU benchmark is a separate invocation. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "net_main %s:%d: %s\n", __func__, __LINE__, #x); abort(); \
} } while (0)

server_static_t svs;
qsocket_t *net_freeSockets, *net_activeSockets;
int net_numsockets, net_driverlevel, net_activeconnections;
double net_time;
static double now;
static int samples, allocated;
static qsocket_t pool[5];
static char trace[16384];
static size_t length;

static void emit(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(trace + length, sizeof(trace) - length, fmt, ap);
	va_end(ap);
	CHECK(n >= 0 && (size_t)n < sizeof(trace) - length);
	length += n;
}

void *Hunk_AllocName(int size, const char *name)
{
	CHECK(size == sizeof(qsocket_t) && !strcmp(name, "qsocket"));
	CHECK(allocated < 5);
	return &pool[allocated++];
}

double Sys_DoubleTime(void)
{
	++samples;
	return now;
}

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("fatal ", stderr);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
	_exit(77);
}

static int slot(const qsocket_t *s)
{
	if (!s) return -1;
	for (int i = 0; i < 5; ++i) if (s == &pool[i]) return i;
	abort();
}

static void snapshot(const char *op)
{
	emit("socket %s %d %d %a %d %d", op, net_numsockets, samples, net_time,
		slot(net_freeSockets), slot(net_activeSockets));
	for (int i = 0; i < 5; ++i) {
		/* Normalize only the link. FNV-1a covers every other byte, including
		 * padding, untouched message tails and the never-allocated slot. */
		const byte *p = (const byte *)&pool[i];
		unsigned long long hash = 14695981039346656037ULL;
		for (size_t j = sizeof(pool[i].next); j < sizeof(pool[i]); ++j)
			hash = (hash ^ p[j]) * 1099511628211ULL;
		emit(" %d:%016llx", slot(pool[i].next), hash);
	}
	emit("\n");
}

static void init(qboolean local)
{
	memset(pool, 0, sizeof(pool));
	net_freeSockets = net_activeSockets = NULL;
	net_activeconnections = samples = allocated = 0;
	net_driverlevel = 1;
	svs.maxclients = 4;
	now = 17.125;
	NET_InitSocketPool(4, local);
	CHECK(net_numsockets == 4 + local && allocated == net_numsockets);
	CHECK(net_time == now && samples == 1);
}

static void status(const qsocket_t *s)
{
	const char *address = NET_QSocketGetAddressString(s);
	CHECK(address == s->address && memchr(address, 0, sizeof(s->address)));
	emit("status %d %a %s\n", slot(s), NET_QSocketGetTime(s), address);
}

static void sockets(qboolean local, int fatal)
{
	qsocket_t *s[5];
	init(local);
	snapshot("init");
	net_activeconnections = svs.maxclients;
	CHECK(!NET_NewQSocket());
	snapshot("full");
	net_activeconnections = 0;
	for (int i = 0; i < net_numsockets; ++i) {
		now += 0.25;
		CHECK(SetNetTime() == now);
		s[i] = NET_NewQSocket();
		CHECK(s[i] && NET_QSocketGetTime(s[i]) == now);
		status(s[i]);
		snapshot("open");
	}
	CHECK(!NET_NewQSocket());
	snapshot("empty");
	/* Drivers replace the placeholder; status must return this socket's
	 * storage and connection time, not a constant or the current time. */
	strcpy(s[0]->address, "192.0.2.7:26900");
	status(s[0]);
	memset(&s[1]->connecttime, 0x5a, sizeof(*s[1]) - offsetof(qsocket_t, connecttime));
	NET_FreeQSocket(s[1]);
	snapshot("middle");
	net_driverlevel = 0;
	qsocket_t *reuse = NET_NewQSocket();
	CHECK(reuse == s[1]);
	status(reuse);
	snapshot("reuse");
	NET_FreeQSocket(s[0]);
	snapshot("tail");
	NET_FreeQSocket(reuse);
	snapshot("head");
	if (fatal) {
		NET_FreeQSocket(reuse);
		abort();
	}
	while (net_activeSockets) NET_FreeQSocket(net_activeSockets);
	snapshot("drain");
}

static PollProcedure nodes[5];
static int calls[5], order[16], used;
static void callback(void *arg)
{
	PollProcedure *p = arg;
	int id = (int)(p - nodes);
	CHECK(id >= 0 && id < 5 && used < 16);
	order[used++] = id;
	++calls[id];
	/* Self-rescheduling changes the link the original follows on return. */
	if (id == 2 && calls[id] == 1) SchedulePollProcedure(p, 0.5);
	if (id == 3) SchedulePollProcedure(&nodes[4], 0.0);
}

static void poll_at(double t)
{
	now = t;
	NET_Poll();
	emit("poll %d %a", samples, net_time);
	for (int i = 0; i < 5; ++i) {
		PollProcedure *p = &nodes[i];
		CHECK(p->procedure == callback && p->arg == p);
		int next = -1;
		if (p->next) {
			for (next = 0; next < 5 && p->next != &nodes[next]; ++next) {}
			CHECK(next < 5);
		}
		emit(" %d:%a", next, p->nextTime);
	}
	emit(" %d:", used);
	for (int i = 0; i < used; ++i) emit("%d", order[i]);
	for (int i = used; i < 16; ++i) CHECK(!order[i]);
	emit("\n");
}

const char *observe(void)
{
#ifndef GENERATE
	extern size_t H2QSocket_sizeof(void), H2QSocket_driverdata_offset(void);
	extern size_t H2QSocket_receiveMessage_offset(void);
	extern size_t H2PollProcedure_sizeof(void), H2PollProcedure_procedure_offset(void);
	CHECK(H2QSocket_sizeof() == sizeof(qsocket_t));
	CHECK(H2QSocket_driverdata_offset() == offsetof(qsocket_t, driverdata));
	CHECK(H2QSocket_receiveMessage_offset() == offsetof(qsocket_t, receiveMessage));
	CHECK(H2PollProcedure_sizeof() == sizeof(PollProcedure));
	CHECK(H2PollProcedure_procedure_offset() == offsetof(PollProcedure, procedure));
#endif
	sockets(false, 0);
#ifndef SERVERONLY
	sockets(true, 0);
#endif
	samples = 0;
	for (int i = 0; i < 5; ++i) {
		nodes[i].procedure = callback;
		nodes[i].arg = &nodes[i];
	}
	poll_at(10);
	now = 11;
	SchedulePollProcedure(&nodes[0], 4);
	SchedulePollProcedure(&nodes[1], 1);
	SchedulePollProcedure(&nodes[2], 1);
	SchedulePollProcedure(&nodes[3], -0.25);
	CHECK(net_time == 10);
	poll_at(10.5);
	poll_at(11);
	poll_at(11);
	poll_at(12);
	CHECK(used == 3 && order[2] == 2);
	poll_at(12);
	poll_at(12.5);
	poll_at(20);
	poll_at(21);
	CHECK(used == 6 && order[3] == 1 && order[4] == 2 && order[5] == 0);
	return trace;
}

void double_free(int local) { sockets(local, 1); }

#ifdef CARGO_TEST
void reset_pool(void) { init(false); }
void max_clients(int n) { svs.maxclients = n; }
void set_clock(double t) { now = t; }
#else
static void tick(void *arg) { ++*(int *)arg; }
static clock_t timed(void)
{
	int ticks = 0;
	PollProcedure p = {NULL, 0, tick, &ticks};
	init(false);
	clock_t start = clock();
	for (int i = 0; i < 200000; ++i) {
		qsocket_t *a = NET_NewQSocket(), *b = NET_NewQSocket();
		SchedulePollProcedure(&p, 0.125);
		now += 0.125;
		NET_Poll();
		NET_FreeQSocket(a);
		NET_FreeQSocket(b);
	}
	CHECK(ticks == 200000);
	return clock() - start;
}

int main(int argc, char **argv)
{
	if (argc == 1) {
		fputs(observe(), stdout);
	} else if (!strcmp(argv[1], "--timed")) {
		clock_t best = 0;
		for (int i = 0; i < 5; ++i) {
			clock_t elapsed = timed();
			CHECK(elapsed > 0);
			if (!i || elapsed < best) best = elapsed;
		}
		printf("%lld\n", (long long)best);
	} else {
		double_free(atoi(argv[1]));
	}
	return 0;
}
#endif
