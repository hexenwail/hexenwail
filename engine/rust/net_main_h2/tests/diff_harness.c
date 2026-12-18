/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compare the C and Rust queue implementations using the same hunk, caller
 * nodes, timer samples and globals. No wall-clock waits or live sockets. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "net_main %s:%d: %s\n", __func__, __LINE__, #x); exit(1); \
} } while (0)

extern size_t H2QSocket_sizeof(void), H2QSocket_driverdata_offset(void);
extern size_t H2QSocket_receiveMessage_offset(void);
extern size_t H2PollProcedure_sizeof(void), H2PollProcedure_procedure_offset(void);

server_static_t svs;
qsocket_t *net_freeSockets, *net_activeSockets;
int net_numsockets, net_driverlevel, net_activeconnections;
double net_time;
static double now;
static int samples, allocated;
static qsocket_t pool[5];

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

static const char *expected_error;
void Sys_Error(const char *fmt, ...)
{
	char text[128];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (expected_error && !strcmp(expected_error, text)) _exit(77);
	fprintf(stderr, "unexpected error: %s\n", text);
	_exit(1);
}

/* Rename only the functions. Reuse the same addresses in both passes so we
 * can compare every byte of recycled sockets, including stale payloads. */
#define SetNetTime c_SetNetTime
#define NET_InitSocketPool c_NET_InitSocketPool
#define NET_NewQSocket c_NET_NewQSocket
#define NET_FreeQSocket c_NET_FreeQSocket
#define NET_QSocketGetTime c_NET_QSocketGetTime
#define NET_QSocketGetAddressString c_NET_QSocketGetAddressString
#define SchedulePollProcedure c_SchedulePollProcedure
#define NET_Poll c_NET_Poll
#include "net_main_original.c"
#undef SetNetTime
#undef NET_InitSocketPool
#undef NET_NewQSocket
#undef NET_FreeQSocket
#undef NET_QSocketGetTime
#undef NET_QSocketGetAddressString
#undef SchedulePollProcedure
#undef NET_Poll

typedef struct {
	double (*time)(void);
	void (*init)(int, qboolean);
	qsocket_t *(*open)(void);
	void (*release)(qsocket_t *);
	double (*connected)(const qsocket_t *);
	const char *(*address)(const qsocket_t *);
	void (*schedule)(PollProcedure *, double);
	void (*poll)(void);
} api_t;

static const api_t original = {
	c_SetNetTime, c_NET_InitSocketPool, c_NET_NewQSocket, c_NET_FreeQSocket,
	c_NET_QSocketGetTime, c_NET_QSocketGetAddressString, c_SchedulePollProcedure, c_NET_Poll
};
static const api_t port = {
	SetNetTime, NET_InitSocketPool, NET_NewQSocket, NET_FreeQSocket,
	NET_QSocketGetTime, NET_QSocketGetAddressString, SchedulePollProcedure, NET_Poll
};
static const api_t *api;
static FILE *trace;
static int comparisons;

static void compare(const void *value, size_t size)
{
	static byte expected[sizeof(pool)];
	CHECK(size <= sizeof(expected));
	if (api == &original) {
		CHECK(fwrite(value, size, 1, trace) == 1);
	} else {
		CHECK(fread(expected, size, 1, trace) == 1);
		CHECK(!memcmp(value, expected, size));
		++comparisons;
	}
}
#define RECORD(x) compare(&(x), sizeof(x))

static void snapshot(void)
{
	RECORD(samples);
	RECORD(net_time);
	RECORD(net_freeSockets);
	RECORD(net_activeSockets);
	RECORD(pool);
}

static void init(qboolean local)
{
	memset(pool, 0, sizeof(pool));
	net_freeSockets = net_activeSockets = NULL;
	net_activeconnections = samples = allocated = 0;
	net_driverlevel = 1;
	svs.maxclients = 4;
	now = 17.125;
	api->init(4, local);
	CHECK(net_numsockets == 4 + local && allocated == net_numsockets);
	CHECK(net_time == now && samples == 1);
}

static void sockets(qboolean local)
{
	qsocket_t *s[5], *reuse;
	int i, status;
	pid_t child;
	init(local);
	snapshot();
	net_activeconnections = svs.maxclients;
	CHECK(!api->open());
	snapshot();
	net_activeconnections = 0;
	for (i = 0; i < net_numsockets; ++i) {
		now += 0.25;
		CHECK(api->time() == now);
		s[i] = api->open();
		CHECK(s[i] && api->connected(s[i]) == now);
		CHECK(api->address(s[i]) == s[i]->address && !strcmp(s[i]->address, "UNSET ADDRESS"));
		snapshot();
	}
	CHECK(!api->open());
	/* Dirty every non-link field, then free a middle node and reuse it. */
	memset(&s[1]->connecttime, 0x5a, sizeof(*s[1]) - offsetof(qsocket_t, connecttime));
	api->release(s[1]);
	snapshot();
	net_driverlevel = 0;
	reuse = api->open();
	CHECK(reuse == s[1]);
	snapshot();
	api->release(s[0]); /* tail */
	snapshot();
	api->release(reuse); /* head */
	snapshot();
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		expected_error = api == &original ? "c_NET_FreeQSocket: not active" : "NET_FreeQSocket: not active";
		api->release(reuse);
		_exit(1);
	}
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 77);
	while (net_activeSockets) api->release(net_activeSockets);
	snapshot();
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
	/* Original net_main follows the rescheduled node's new link, not
	 * the old successor. The other due node waits for the next poll. */
	if (id == 2 && calls[id] == 1) api->schedule(p, 0.5);
	if (id == 3) api->schedule(&nodes[4], 0.0);
}

static void poll_at(double t)
{
	now = t;
	api->poll();
	RECORD(samples);
	RECORD(net_time);
	RECORD(nodes);
	RECORD(used);
	RECORD(order);
}

static void polls(void)
{
	int i;
	memset(nodes, 0, sizeof(nodes));
	memset(calls, 0, sizeof(calls));
	memset(order, 0, sizeof(order));
	used = samples = 0;
	for (i = 0; i < 5; ++i) {
		nodes[i].procedure = callback;
		nodes[i].arg = &nodes[i];
	}
	poll_at(10);
	now = 11;
	api->schedule(&nodes[0], 4);
	api->schedule(&nodes[1], 1);
	api->schedule(&nodes[2], 1);
	api->schedule(&nodes[3], -0.25);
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
}

static void replay(const api_t *impl)
{
	api = impl;
	sockets(false);
#ifndef SERVERONLY
	sockets(true);
#endif
	polls();
}

static int ticks;
static void tick(void *arg) { ++*(int *)arg; }
static clock_t timed(const api_t *impl)
{
	PollProcedure p = {NULL, 0, tick, &ticks};
	clock_t start;
	int i;
	api = impl;
	init(false);
	ticks = 0;
	start = clock();
	for (i = 0; i < 200000; ++i) {
		qsocket_t *a = impl->open(), *b = impl->open();
		impl->schedule(&p, 0.125);
		now += 0.125;
		impl->poll();
		impl->release(a);
		impl->release(b);
	}
	CHECK(ticks == i);
	return clock() - start;
}

int main(void)
{
	clock_t c = 0, rust = 0;
	int i;
	CHECK(H2QSocket_sizeof() == sizeof(qsocket_t));
	CHECK(H2QSocket_driverdata_offset() == offsetof(qsocket_t, driverdata));
	CHECK(H2QSocket_receiveMessage_offset() == offsetof(qsocket_t, receiveMessage));
	CHECK(H2PollProcedure_sizeof() == sizeof(PollProcedure));
	CHECK(H2PollProcedure_procedure_offset() == offsetof(PollProcedure, procedure));
	trace = tmpfile();
	CHECK(trace);
	replay(&original);
	rewind(trace);
	replay(&port);
	CHECK(fgetc(trace) == EOF && !ferror(trace));
	fclose(trace);
	for (i = 0; i < 5; ++i) {
		clock_t a = timed(&original), b = timed(&port);
		if (!i || a < c) c = a;
		if (!i || b < rust) rust = b;
	}
	CHECK(c > 0 && rust > 0);
	printf("H2 socket/poll CPU: %.2fx C (limit 2x)\n", (double)rust/c);
	CHECK(rust <= 2*c);
	printf("PASS: %d socket, clock and poll comparisons\n", comparisons);
	return 0;
}
