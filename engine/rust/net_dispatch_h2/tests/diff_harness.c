/* SPDX-License-Identifier: GPL-2.0-or-later
 * Both dispatchers use the engine's discovery, poll queue, socket pool and
 * client cursor. Only the clock, driver callbacks and console are scripted. */
#include "net_main.c"
/* The dispatch-only archive deliberately omits the lifecycle port. Use
 * its C oracle for discovery on both sides of the dispatch comparison. */
#ifdef SERVERONLY
#define listening true
#else
#define listening net_listening
#endif
#define dfunc net_drivers[net_driverlevel]
#include "../../net_lifecycle_h2/tests/original.c"
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "dispatch %s:%d: %s\n", __func__, __LINE__, #x); exit(1); \
} } while (0)

#define NET_Connect c_NET_Connect
#define NET_CheckNewConnections c_NET_CheckNewConnections
#define NET_Close c_NET_Close
#define NET_GetMessage c_NET_GetMessage
#define NET_SendMessage c_NET_SendMessage
#define NET_MaxUnreliableMessage c_NET_MaxUnreliableMessage
#define NET_IsLocalConnection c_NET_IsLocalConnection
#define NET_SendUnreliableMessage c_NET_SendUnreliableMessage
#define NET_CanSendMessage c_NET_CanSendMessage
#define NET_SendToAll c_NET_SendToAll
/* The original diagnostics use the public function name, not our c_ prefix. */
#undef __thisfunc__
#define __thisfunc__ (__func__ + 2)
#include "net_dispatch_original.c"
#undef NET_Connect
#undef NET_CheckNewConnections
#undef NET_Close
#undef NET_GetMessage
#undef NET_SendMessage
#undef NET_MaxUnreliableMessage
#undef NET_IsLocalConnection
#undef NET_SendUnreliableMessage
#undef NET_CanSendMessage
#undef NET_SendToAll

typedef struct {
#ifndef SERVERONLY
	qsocket_t *(*connect)(const char *);
#endif
	qsocket_t *(*accept)(void);
	void (*close)(qsocket_t *);
	int (*get)(qsocket_t *);
	int (*send)(qsocket_t *, sizebuf_t *);
	int (*limit)(qsocket_t *);
	qboolean (*local)(qsocket_t *);
	int (*unreliable)(qsocket_t *, sizebuf_t *);
	qboolean (*can)(qsocket_t *);
	int (*all)(sizebuf_t *, double);
} api_t;

static const api_t original = {
#ifndef SERVERONLY
	c_NET_Connect,
#endif
	c_NET_CheckNewConnections, c_NET_Close, c_NET_GetMessage, c_NET_SendMessage,
	c_NET_MaxUnreliableMessage, c_NET_IsLocalConnection, c_NET_SendUnreliableMessage,
	c_NET_CanSendMessage, c_NET_SendToAll
};
static const api_t rust = {
#ifndef SERVERONLY
	NET_Connect,
#endif
	NET_CheckNewConnections, NET_Close, NET_GetMessage, NET_SendMessage,
	NET_MaxUnreliableMessage, NET_IsLocalConnection, NET_SendUnreliableMessage,
	NET_CanSendMessage, NET_SendToAll
};
static const api_t *api;

#ifdef SERVERONLY
enum { REMOTE = 0 };
#else
enum { REMOTE = 1 };
#endif
const int net_numdrivers = REMOTE + 1;
net_driver_t net_drivers[REMOTE + 1];
server_static_t svs;
client_t *host_client;
static client_t clients[MAX_CLIENTS];
static qsocket_t pool[MAX_CLIENTS];
static sizebuf_t data;
static double now;
static int timing, samples, winner, receive_result, send_result;
static unsigned ready[MAX_CLIENTS];

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	exit(1);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("print %u: ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

double Sys_DoubleTime(void)
{
	double result = now;
	now += 0.125;
	++samples;
	return result;
}

static int slot(const qsocket_t *s) { return s ? (int)(s - pool) : -1; }

static void snapshot(const char *op, int result, const qsocket_t *s)
{
	printf("%s %d driver=%d host=%td clocks=%d time=%.3f lists=%d/%d stats=%d/%d/%d/%d",
	       op, result, net_driverlevel, host_client - clients, samples, net_time,
	       slot(net_activeSockets), slot(net_freeSockets), messagesSent, messagesReceived,
	       unreliableMessagesSent, unreliableMessagesReceived);
	if (s) printf(" socket=%d/%d/%.3f", slot(s), s->disconnected, s->lastMessageTime);
	putchar('\n');
}

static qsocket_t *accept_driver(int driver)
{
	CHECK(net_driverlevel == driver);
	if (!timing) printf("accept %d %.3f\n", driver, net_time);
	return driver == winner ? &pool[driver] : NULL;
}

static void event(const char *name, int driver, qsocket_t *s)
{
	CHECK(s->driver == driver && !s->disconnected);
	printf("%s driver=%d slot=%d host=%td clocks=%d time=%.3f\n",
	       name, driver, slot(s), host_client - clients, samples, net_time);
}

/* Distinct callbacks make a wrong table index observable even when two
 * sockets have identical message and readiness scripts. */
#define CALLBACKS(tag, id) \
static qsocket_t *tag##_accept(void) { return accept_driver(id); } \
static int tag##_get(qsocket_t *s) { \
	if (!timing) event("get", id, s); \
	return receive_result; \
} \
static int tag##_send(qsocket_t *s, sizebuf_t *b) { \
	if (!timing) { CHECK(b == &data); event("send", id, s); } \
	return send_result; \
} \
static int tag##_unreliable(qsocket_t *s, sizebuf_t *b) { \
	if (!timing) { CHECK(b == &data); event("unreliable", id, s); } \
	return send_result; \
} \
static qboolean tag##_can(qsocket_t *s) { \
	if (timing) return true; \
	event("can", id, s); \
	unsigned *bits = &ready[slot(s)]; \
	qboolean result = *bits & 1; \
	*bits >>= 1; \
	return result; \
} \
static void tag##_close(qsocket_t *s) { event("close", id, s); }

#define DRIVER(tag) .name = #tag, .initialized = true, .CheckNewConnections = tag##_accept, \
	.QGetMessage = tag##_get, .QSendMessage = tag##_send, .SendUnreliableMessage = tag##_unreliable, \
	.CanSendMessage = tag##_can, .Close = tag##_close

CALLBACKS(remote, REMOTE)
#ifndef SERVERONLY
CALLBACKS(loop, 0)
net_landriver_t net_landrivers[] = {{.name = "UDP"}};
static int discovered, no_response;

static void populate(int count)
{
	hostCacheCount = count;
	hostcache[0] = (hostcache_t){.name = "Tower", .cname = "192.0.2.1:26900", .driver = REMOTE,
	                            .map = "demo1", .users = 1, .maxusers = 4};
	hostcache[1] = (hostcache_t){.name = "Cellar", .cname = "local", .driver = 0};
}

static void search(qboolean xmit)
{
	printf("search %d xmit=%d silent=%d time=%.3f\n", net_driverlevel, xmit, slistSilent, net_time);
	if (!xmit && net_driverlevel == REMOTE) populate(discovered);
}

static qsocket_t *connect_driver(int driver, const char *host)
{
	CHECK(driver == net_driverlevel);
	if (!timing) printf("connect %d %s fallback=%d time=%.3f\n", driver, host, net_connect_no_response, net_time);
	if (driver == REMOTE) net_connect_no_response = no_response;
	return driver == winner ? &pool[driver] : NULL;
}
static qsocket_t *remote_connect(const char *host) { return connect_driver(REMOTE, host); }
static qsocket_t *loop_connect(const char *host) { return connect_driver(0, host); }
#endif

static void reset(int count)
{
	now = 100.0;
	net_time = 0;
	net_messagetimeout.value = 300;
	samples = 0;
	receive_result = 0;
	send_result = 1;
	winner = -1;
	net_driverlevel = 7;
	messagesSent = 9;
	messagesReceived = 19;
	unreliableMessagesSent = 29;
	unreliableMessagesReceived = 39;
	net_drivers[REMOTE] = (net_driver_t){DRIVER(remote)};
#ifndef SERVERONLY
	net_drivers[REMOTE].SearchForHosts = search;
	net_drivers[REMOTE].Connect = remote_connect;
	net_drivers[0] = (net_driver_t){DRIVER(loop), .SearchForHosts = search, .Connect = loop_connect};
	listening = false;
	hostCacheCount = discovered = no_response = 0;
#endif
	svs.maxclients = count;
	svs.clients = host_client = clients;
	net_activeSockets = net_freeSockets = NULL;
	for (int i = 0; i < count; ++i) {
		pool[i].driver = REMOTE;
		pool[i].disconnected = false;
		pool[i].lastMessageTime = now - 5;
		pool[i].next = net_activeSockets;
		net_activeSockets = &pool[i];
		clients[i].active = true;
		clients[i].netconnection = &pool[i];
		ready[i] = 3;
	}
}

#ifndef SERVERONLY
static void connect_case(const char *host, int available, int success)
{
	winner = success;
	discovered = available;
	net_connect_no_response = true;
	qsocket_t *s = api->connect(host);
	snapshot("connect", slot(s), s);
	printf("cache=%d silent=%d fallback=%d\n", hostCacheCount, slistSilent, net_connect_no_response);
	CHECK(slot(s) == success && !slistInProgress && net_connect_no_response == no_response);
}

static void connections(void)
{
	reset(2);
	connect_case(NULL, 0, -1);
	connect_case("", 2, -1);
	connect_case("cELLar", 0, 0);       /* cached, no discovery */
	connect_case("Tower", 0, REMOTE);
	connect_case(NULL, 1, REMOTE);      /* unique automatic target */
	hostCacheCount = 0;
	connect_case("tOwEr", 2, REMOTE);  /* resolved by discovery */
	net_drivers[0].initialized = false;
	connect_case("198.51.100.2", 0, REMOTE);
	connect_case("rejected", 2, -1);
	no_response = 1;
	connect_case("silent", 0, -1);
}
#endif

static void accepts(void)
{
	reset(2);
	winner = REMOTE;
#ifndef SERVERONLY
	snapshot("not listening", slot(api->accept()), NULL);
	winner = 0;
	snapshot("local only", slot(api->accept()), NULL);
	winner = REMOTE;
	listening = true;
#endif
	snapshot("listening", slot(api->accept()), NULL);
	net_drivers[REMOTE].initialized = false;
	snapshot("uninitialized", slot(api->accept()), NULL);
	net_drivers[REMOTE].initialized = true;
	winner = -1;
	snapshot("none", slot(api->accept()), NULL);
}

static void messages(qsocket_t *s)
{
	snapshot("local", api->local(s), s);
	snapshot("limit", api->limit(s), s);
	snapshot("can", api->can(s), s);
	snapshot("get", api->get(s), s);
	snapshot("send", api->send(s, &data), s);
	snapshot("unreliable", api->unreliable(s, &data), s);
}

static void sockets(void)
{
	reset(net_numdrivers);
	messages(NULL);
	api->close(NULL);
	for (int d = 0; d < net_numdrivers; ++d) {
		qsocket_t *s = &pool[d];
		s->driver = d;
		ready[d] = 10;
		for (int r = -1; r <= 3; ++r) {
			receive_result = send_result = r;
			messages(s);
		}
		net_messagetimeout.value = 1.5;
		receive_result = 0;
		s->lastMessageTime = now - 1.5;
		snapshot("at timeout", api->get(s), s);
		snapshot("past timeout", api->get(s), s);
		CHECK(s->disconnected == !IS_LOOP_DRIVER(d));
		api->close(s);
		snapshot("closed", 0, s);
		api->close(s);
		messages(s);
		net_messagetimeout.value = 300;
	}
	CHECK(!net_activeSockets);
}

static void broadcast(double limit, int pending)
{
	int result = api->all(&data, limit);
	snapshot("broadcast", result, &pool[0]);
	CHECK(result == pending && host_client == clients + svs.maxclients);
}

static void broadcasts(void)
{
	reset(0);
	broadcast(0, 0);
#ifndef SERVERONLY
	reset(1);
	pool[0].driver = 0;
	ready[0] = 0;
	broadcast(0, 0);
#endif
	reset(MAX_CLIENTS);
	for (int i = 2; i < MAX_CLIENTS - 1; ++i) clients[i].active = false;
	clients[1].netconnection = NULL;
#ifndef SERVERONLY
	clients[3].active = true;
	pool[3].driver = 0;
#endif
	ready[0] = 10; /* pump a receive both before sending and before the ACK */
	receive_result = 2;
	broadcast(10, 0);
	CHECK(!ready[0] && !ready[MAX_CLIENTS - 1]);
	reset(1);
	send_result = -1; /* a failed write still moves on to the ACK pass */
	broadcast(10, 0);
	reset(1);
	broadcast(0.375, 1); /* exactly at deadline after send; next pass sees ACK */
	CHECK(!ready[0] && samples == 6);
	reset(2);
	ready[0] = 0;
	broadcast(0, 2);
	reset(2);
	ready[0] = 0;
	net_messagetimeout.value = 1;
	broadcast(1.5, 1);
	CHECK(pool[0].disconnected);
}

static clock_t timed(const api_t *impl)
{
	reset(4);
	timing = 1;
	winner = REMOTE;
	receive_result = 1;
#ifndef SERVERONLY
	listening = true;
	populate(1);
	pool[0].driver = 0;
#endif
	clock_t start = clock();
	for (int i = 0; i < 160000; ++i) {
		qsocket_t *s = &pool[i & 3];
		if (impl->can(s)) impl->send(s, &data);
		impl->unreliable(s, &data);
		impl->get(s);
		if (!(i & 7)) {
			impl->accept();
#ifndef SERVERONLY
			impl->connect("Tower");
#endif
			impl->all(&data, 1.0);
		}
	}
	return clock() - start;
}

static void budget(void)
{
	clock_t c = 0, rs = 0;
	for (int i = 0; i < 5; ++i) {
		clock_t a = timed(&original), b = timed(&rust);
		if (!i || a < c) c = a;
		if (!i || b < rs) rs = b;
	}
	CHECK(c > 0 && rs > 0);
	printf("H2 dispatch CPU: %.2fx C (limit 2x)\n", (double)rs / c);
	CHECK(rs <= 2 * c);
}

extern size_t H2NetDriver_sizeof(void), H2QSocket_sizeof(void);
int main(int argc, char **argv)
{
	alarm(30);
	CHECK(argc == 2 && H2NetDriver_sizeof() == sizeof(net_driver_t));
	CHECK(H2QSocket_sizeof() == sizeof(qsocket_t));
	if (!strcmp(argv[1], "budget")) {
		budget();
		return 0;
	}
	api = !strcmp(argv[1], "c") ? &original : &rust;
#ifndef SERVERONLY
	connections();
#endif
	accepts();
	sockets();
	broadcasts();
	return 0;
}
