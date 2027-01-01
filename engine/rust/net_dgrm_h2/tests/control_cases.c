/* SPDX-License-Identifier: GPL-2.0-or-later
 * Record a single driver's ordered LAN, wire, socket, console and UI events.
 * Each invocation starts with fresh command and poll state. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "net_dgrm.h"
#include "net_dgrm_h2_target.h"
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "control %s:%d: %s\n", __func__, __LINE__, #expr); exit(1); \
} } while (0)

#ifndef ORIGINAL
extern size_t H2QSocket_sizeof(void), H2NetLandriver_sizeof(void), H2NetLandriver_read_offset(void);
#ifndef SERVERONLY
extern size_t H2PollProcedure_sizeof(void), H2PollProcedure_procedure_offset(void);
extern size_t H2HostCache_sizeof(void), H2HostCache_addr_offset(void);
#endif
#endif
static const net_driver_t api = {
	.Init = Datagram_Init, .Shutdown = Datagram_Shutdown,
	.Listen = Datagram_Listen, .Close = Datagram_Close,
	.CheckNewConnections = Datagram_CheckNewConnections,
#ifndef SERVERONLY
	.SearchForHosts = Datagram_SearchForHosts, .Connect = Datagram_Connect,
#endif
};
static const net_driver_t *const driver = &api;

server_t sv;
server_static_t svs;
sv_globals_t sv_globals;
int sv_protocol;
int net_activeconnections = 2, net_driverlevel = 3;
int messagesSent = 10, messagesReceived = 20, unreliableMessagesSent = 30, unreliableMessagesReceived = 40;
qsocket_t *net_activeSockets, *net_freeSockets;
sizebuf_t net_message;
double net_time;
net_landriver_t net_landrivers[3];
const int net_numlandrivers = 3;
cvar_t hostname = {"hostname", "Tower", CVAR_SERVERINFO};
cmd_source_t cmd_source = src_command;
static char *args[] = {"engine", "-nolan"};
static quakeparms_t parms = {.argc = 1, .argv = args};
quakeparms_t *host_parms = &parms;
static float dm;
static int message[NET_MAXMESSAGE / sizeof(int)];
static qsocket_t pool[3];
static int open_fails, connect_fails, connects, opens, closes, init_mask;
static int accept_id, timing;
static const char *expected_fatal;

#ifndef SERVERONLY
#ifdef ORIGINAL
client_static_t cls;
#endif
int cl_protocol, hostCacheCount;
hostcache_t hostcache[HOSTCACHESIZE];
qboolean m_return_onerror, net_connect_no_response;
char m_return_reason[32];
enum m_state_e m_state, m_return_state = m_slist;
static PollProcedure *pending;
#endif

void Sys_Error(const char *fmt, ...)
{
	char text[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (expected_fatal && !strcmp(text, expected_fatal)) _exit(77);
	fprintf(stderr, "unexpected Sys_Error: %s\n", text);
	_exit(1);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	char text[512];
	va_start(ap, fmt);
	int len = vsnprintf(text, sizeof(text), fmt, ap);
	CHECK(len >= 0 && len < sizeof(text));
	printf("console %u: \"", flags);
	const char *p = text;
	/* StrAddr prints the two native family bytes. Check, then canonicalize
	 * just those bytes (Linux and BSD sockaddr_in differ here). */
	if (!strncmp(p, "Expected: ", 10) || !strncmp(p, "Received: ", 10)) {
		struct sockaddr_in in = {.sin_family = AF_INET};
		const byte *bytes = (const byte *)&in;
		char family[5];
		snprintf(family, sizeof(family), "%02x%02x", bytes[0], bytes[1]);
		CHECK(!strncmp(p + 10, family, 4));
		printf("%.10sIPv4:", p);
		p += 14;
	}
	for (; *p; ++p) {
		if (*p == '\n') fputs("\\n", stdout);
		else {
			if (*p == '\\' || *p == '"') putchar('\\');
			putchar(*p);
		}
	}
	puts("\"");
	va_end(ap);
}

void SV_ClientPrintf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("client %u: ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

static const char *commands[] = {"net_stats", "ban",
#ifndef SERVERONLY
	"test", "test2",
#endif
};
static xcommand_t callbacks[sizeof(commands) / sizeof(*commands)];
static int command_count, argc;
static const char **argv;

void Cmd_AddCommand(const char *name, xcommand_t fn)
{
	printf("register %s\n", name);
	CHECK(command_count < sizeof(callbacks) / sizeof(*callbacks));
	CHECK(!strcmp(name, commands[command_count]) && fn);
	callbacks[command_count++] = fn;
}
int Cmd_Argc(void) { return argc; }
const char *Cmd_Argv(int n) { return n < argc ? argv[n] : ""; }

static void invoke(const char **words)
{
	argv = words;
	for (argc = 0; words[argc]; ++argc) printf(" %s", words[argc]);
	puts(":");
	for (int i = 0; i < command_count; ++i) {
		if (!strcmp(commands[i], words[0])) {
			callbacks[i]();
			return;
		}
	}
	CHECK(0);
}
#define command(...) invoke((const char *[]){__VA_ARGS__, NULL})

cvar_t *Cvar_FindVarAfter(const char *prev, unsigned int flags)
{
	static cvar_t rule = {"fraglimit", "12", CVAR_SERVERINFO};
	CHECK(flags == CVAR_SERVERINFO);
	if (!timing) printf("rule after '%s'\n", prev);
	return !*prev ? &rule : !strcmp(prev, rule.name) ? &hostname : NULL;
}

qsocket_t *NET_NewQSocket(void)
{
	qsocket_t *s = net_freeSockets;
	printf("allocate %d\n", s ? (int)(s - pool) : -1);
	if (!s) return NULL;
	net_freeSockets = s->next;
	*s = (qsocket_t){.driver = net_driverlevel, .canSend = true, .connecttime = net_time,
	                  .next = net_activeSockets, .socket = INVALID_SOCKET};
	return net_activeSockets = s;
}
void NET_FreeQSocket(qsocket_t *s)
{
	printf("free %td\n", s - pool);
	qsocket_t **link = &net_activeSockets;
	while (*link && *link != s) link = &(*link)->next;
	CHECK(*link == s);
	*link = s->next;
	s->next = net_freeSockets;
	net_freeSockets = s;
	s->disconnected = true;
}
void NET_Close(qsocket_t *s)
{
	printf("NET_Close %td\n", s - pool);
	driver->Close(s);
	NET_FreeQSocket(s);
}

/* Fixed native addresses. The source port is significant: compare returns
 * 1 for the same IP at a different port and -1 for a different host. */
static struct qsockaddr address(unsigned host, int port)
{
	struct sockaddr_in in = {.sin_family = AF_INET, .sin_port = htons(port),
	                         .sin_addr.s_addr = htonl(0x0a000000 | host)};
	struct qsockaddr addr;
	memcpy(&addr, &in, sizeof(addr));
	return addr;
}
static int port_of(struct qsockaddr *addr)
{
	unsigned short port;
	memcpy(&port, addr->qsa_data, sizeof(port));
	return ntohs(port);
}
static int set_port(struct qsockaddr *addr, int port)
{
	printf("set port %d\n", port);
	unsigned short p = htons(port);
	memcpy(addr->qsa_data, &p, sizeof(p));
	return 0;
}
static int compare(struct qsockaddr *a, struct qsockaddr *b)
{
	if (a->qsa_family != b->qsa_family || memcmp(a->qsa_data + 2, b->qsa_data + 2, 4)) return -1;
	return port_of(a) == port_of(b) ? 0 : 1;
}
static const char *text_of(struct qsockaddr *addr)
{
	static char text[32];
	if (timing) return "10.0.0.1:26900";
	snprintf(text, sizeof(text), "10.0.0.%u:%d", addr->qsa_data[5], port_of(addr));
	return text;
}
static int resolve(const char *name, struct qsockaddr *addr)
{
	unsigned host = 1;
	int port = 26900;
	printf("resolve %s\n", name);
	if (strcmp(name, "remote") && sscanf(name, "10.0.0.%u:%d", &host, &port) != 2) return -1;
	*addr = address(host, port);
	return 0;
}
static int reverse(struct qsockaddr *addr, char *name)
{
	printf("reverse %s\n", text_of(addr));
	strcpy(name, "remote");
	return 0;
}
static int local_address(sys_socket_t fd, struct qsockaddr *addr)
{
	if (!timing) printf("local %d\n", fd);
	*addr = fd < 20 ? address(9, 26900) : address(1, fd < 100 ? 26900 : 0x1234);
	return 0;
}
static sys_socket_t open_socket(int port)
{
	printf("open %d\n", port);
	CHECK(!port);
	return open_fails ? INVALID_SOCKET : 100 + opens++;
}
static int close_socket(sys_socket_t fd)
{
	printf("close %d\n", fd);
	++closes;
	return 0;
}
static int connect_socket(sys_socket_t fd, struct qsockaddr *addr)
{
	printf("connect %d %s\n", fd, text_of(addr));
	return ++connects == connect_fails ? -1 : 0;
}

/* Golden wire samples, independent of the driver constants and codec. */
#define CONNECT "\x80\0\0\x0e\x01HEXENII\0\5"
#define DISCOVER "\x80\0\0\x0e\x02HEXENII\0\5"
#define ACCEPT "\x80\0\0\x09\x81\x34\x12\0\0"
#define PLAYER "\x80\0\0\x06\x03\1"
#define PLAYER_REPLY "\x80\0\0\x1c\x84\1Ada\0\x2f\0\0\0\xfd\xff\xff\xff\x7d\0\0\0guest\0"
#define RULE "\x80\0\0\x06\x04\0"
#define RULE_REPLY "\x80\0\0\x12\x85" "fraglimit\0" "12\0"
#define END_RULES "\x80\0\0\x05\x85"
#define INFO "\x80\0\0\x23\x83" "10.0.0.1:26900\0Tower\0demo2\0\2\3\5"
#define WIRE(s) s, (int)sizeof(s) - 1

typedef struct {
	int len;
	struct qsockaddr addr;
	byte bytes[512];
} frame_t;
static frame_t inputs[24], output;
static int head, tail, writes;
static struct qsockaddr client, server;
static frame_t *enqueue(struct qsockaddr from, const char *data, int len)
{
	if (head == tail) head = tail = 0;
	CHECK(tail < sizeof(inputs) / sizeof(*inputs));
	frame_t *f = &inputs[tail++];
	f->addr = from;
	f->len = len;
	if (len > 0) {
		CHECK(len <= (int)sizeof(f->bytes));
		memcpy(f->bytes, data, len);
	}
	return f;
}
static void expect(frame_t *f, const char *data, int len)
{
	CHECK(f->len == len && !memcmp(f->bytes, data, len));
}
static int read_packet(sys_socket_t fd, byte *buf, int max, struct qsockaddr *from)
{
	CHECK(max == NET_MAXMESSAGE);
	printf("read %d ", fd);
	if (head == tail) {
		puts("empty");
		return 0;
	}
	frame_t *f = &inputs[head++];
	printf("%d %s\n", f->len, text_of(&f->addr));
	if (f->len > 0) {
		*from = f->addr;
		memcpy(buf, f->bytes, f->len);
	}
	return f->len;
}
static int write_packet(sys_socket_t fd, byte *buf, int len, struct qsockaddr *to)
{
	CHECK(len >= 5 && len <= (int)sizeof(output.bytes));
	CHECK(buf[0] == 0x80 && !buf[1] && (buf[2] << 8 | buf[3]) == len);
	printf("write %d %s ", fd, text_of(to));
	for (int i = 0; i < len; ++i) printf("%02x", buf[i]);
	putchar('\n');
	++writes;
	output.addr = *to;
	output.len = len;
	memcpy(output.bytes, buf, len);
	return len;
}
static int broadcast(sys_socket_t fd, byte *buf, int len)
{
	struct qsockaddr dest = address(255, 26900);
	int n = write_packet(fd, buf, len, &dest);
	expect(&output, WIRE(DISCOVER));
	return n;
}

#define LAN_CALLBACKS(i) \
static sys_socket_t init##i(void) { printf("init %d\n", i); return init_mask & (1 << i) ? 10 + i : INVALID_SOCKET; } \
static void shutdown##i(void) { printf("shutdown %d\n", i); } \
static void listen##i(qboolean on) { printf("listen %d %d\n", i, on); } \
static sys_socket_t check##i(void) { \
	if (!timing) printf("check %d\n", i); \
	return accept_id == i ? 20 + i : INVALID_SOCKET; \
}
LAN_CALLBACKS(0)
LAN_CALLBACKS(1)
LAN_CALLBACKS(2)
#define LAN(i) (net_landriver_t){ \
	.Init = init##i, .Shutdown = shutdown##i, .Listen = listen##i, .CheckNewConnections = check##i, \
	.Open_Socket = open_socket, .Close_Socket = close_socket, .Connect = connect_socket, \
	.Read = read_packet, .Write = write_packet, .Broadcast = broadcast, .AddrCompare = compare, \
	.AddrToString = text_of, .GetAddrFromName = resolve, .GetNameFromAddr = reverse, \
	.GetSocketAddr = local_address, .GetSocketPort = port_of, .SetSocketPort = set_port }

static void setup(void)
{
	static client_t players[3];
	static edict_t edict;
	static qsocket_t guest = {.connecttime = 74.5, .address = "guest"};
	players[0].active = players[2].active = true;
	players[0].edict = players[2].edict = &edict;
	players[0].netconnection = players[2].netconnection = &guest;
	strcpy(players[0].name, "Bob");
	strcpy(players[2].name, "Ada");
	players[2].colors = 47;
	edict.v.frags = -3.75;
	svs.clients = players;
	svs.maxclients = 3;
	sv.active = true;
	strcpy(sv.name, "demo2");
	sv_globals.deathmatch = &dm;
	net_time = 200.25;
	net_message.data = (byte *)message;
	net_message.maxsize = sizeof(message);
	net_freeSockets = pool;
	pool[0].next = &pool[1];
	pool[1].next = &pool[2];
	net_landrivers[0] = LAN(0);
	net_landrivers[1] = LAN(1);
	net_landrivers[2] = LAN(2);
	accept_id = 2;
	client = address(7, 29500);
	server = address(1, 26900);
}

static void initialize(int mask, int result)
{
	command_count = 0;
	init_mask = mask;
	CHECK(driver->Init() == result);
	CHECK(command_count == (result ? 1 : sizeof(callbacks) / sizeof(*callbacks)));
	for (int i = 0; i < net_numlandrivers; ++i) {
		int enabled = !result && (mask & (1 << i));
		CHECK(net_landrivers[i].initialized == enabled);
		if (enabled) CHECK(net_landrivers[i].controlSock == 10 + i);
	}
}
static void lifecycle(void)
{
	safemode = 1;
	initialize(7, -1);
	safemode = 0;
	parms.argc = 2;
	initialize(7, -1);
	parms.argc = 1;
	initialize(0, -1);
	initialize(5, 0);
	driver->Listen(true);
	driver->Listen(false);
	driver->Shutdown();
	driver->Shutdown();
	driver->Listen(true);
	initialize(4, 0);
}
static void stats(void)
{
	h2_dgram = (h2_dgram_state_t){.packetsSent = 11, .packetsReSent = 22, .packetsReceived = 33,
		.receivedDuplicateCount = 44, .shortPacketCount = 55, .droppedDatagrams = 66};
	qsocket_t *s = NET_NewQSocket();
	strcpy(s->address, "Playing");
	s->sendSequence = 9999;
	s->receiveSequence = 77;
	strcpy(net_freeSockets->address, "Idle");
	net_freeSockets->sendSequence = 88;
	command("net_stats");
	command("net_stats", "*");
	command("net_stats", "PLAYING");
	command("net_stats", "idle");
	command("net_stats", "absent");
	NET_FreeQSocket(s);
}

static void snapshot(qsocket_t *s)
{
	printf("result %d size %d overflow %d cursor %d badread %d\n", s ? (int)(s - pool) : -1,
	       net_message.cursize, net_message.overflowed, msg_readcount, msg_badread);
	if (s) printf("socket %d %d %d %s %s %.2f\n", s->driver, s->landriver, s->socket,
	              text_of(&s->addr), s->address, s->lastMessageTime);
}
static qsocket_t *receive(int replies)
{
	writes = 0;
	qsocket_t *s = driver->CheckNewConnections();
	snapshot(s);
	CHECK(head == tail && writes == replies);
	if (writes) CHECK(!compare(&output.addr, &client) && !net_message.cursize);
	return s;
}
static void request(const char *data, int len, int replies)
{
	enqueue(client, data, len);
	CHECK(!receive(replies));
}
static void bans(void)
{
	sv.active = false;
	command("ban");
	sv.active = true;
	command("ban");
	command("ban", "too", "many", "args");
	command("ban", "10.0.0.7");
	command("ban");
	request(WIRE(CONNECT), 1);
	expect(&output, WIRE("\x80\0\0\x1c\x82You have been banned.\n\0"));
	cmd_source = src_client;
	dm = 1;
	command("ban", "off");
	dm = 0;
	command("ban");
	command("ban", "10.0.0.0", "255.255.255.0");
	command("ban");
	request(WIRE(CONNECT), 1);
	cmd_source = src_command;
	command("ban", "OfF");
	command("ban");
}
static void requests(void)
{
	accept_id = -1;
	CHECK(!receive(0));
	accept_id = 2;
	request(NULL, -1, 0);
	request(WIRE("abc"), 0);
	request(WIRE("\xff\xff\xff\xff"), 0);
	request(WIRE("\0\0\0\5\1"), 0);
	request(WIRE("\x80\0\0\6\1"), 0);
	request(WIRE(PLAYER "\0"), 0); /* trailing byte */
	request(WIRE("\x80\1\0\6\3\1"), 0); /* CTL | DATA */
	request(WIRE("\x80\0\0\5\7"), 0);
	request(WIRE("\x80\0\0\7\2X\0"), 0);
	request(WIRE("\x80\0\0\7\1X\0"), 0);
	request(WIRE(DISCOVER), 1);
	expect(&output, WIRE(INFO));
	request(WIRE(PLAYER), 1);
	expect(&output, WIRE(PLAYER_REPLY));
	request(WIRE("\x80\0\0\6\3\2"), 0);
	request(WIRE(RULE), 1);
	expect(&output, WIRE(RULE_REPLY));
	request(WIRE("\x80\0\0\x0f\4fraglimit\0"), 1);
	request(WIRE("\x80\0\0\x0e\4hostname\0"), 1);
	expect(&output, WIRE(END_RULES));
	request(WIRE("\x80\0\0\x0e\1HEXENII\0\4"), 1);
	expect(&output, WIRE("\x80\0\0\x1c\x82Incompatible version.\n\0"));
	qsocket_t *available = net_freeSockets;
	net_freeSockets = NULL;
	request(WIRE(CONNECT), 1);
	expect(&output, WIRE("\x80\0\0\x16\x82Server is full.\n\0"));
	net_freeSockets = available;
	open_fails = 1;
	request(WIRE(CONNECT), 0);
	open_fails = 0;
	connect_fails = 1;
	request(WIRE(CONNECT), 0);
	connect_fails = 0;
	CHECK(net_freeSockets == available && !net_activeSockets);
	qsocket_t *other = NET_NewQSocket();
	other->driver = 0;
	other->addr = client;
	enqueue(client, WIRE(CONNECT));
	qsocket_t *s = receive(1);
	CHECK(s && s->landriver == 2 && !compare(&s->addr, &client));
	expect(&output, WIRE(ACCEPT));
	net_time += 1.75;
	request(WIRE(CONNECT), 1);
	expect(&output, WIRE(ACCEPT));
	net_time += 0.25;
	request(WIRE(CONNECT), 0);
	CHECK(net_activeSockets == other);
	enqueue(client, WIRE(CONNECT));
	CHECK(receive(1) == s);
	client = address(7, 29501);
	request(WIRE(CONNECT), 0);
	CHECK(net_activeSockets == other);
	NET_FreeQSocket(other);
	CHECK(opens == closes);
}

#ifndef SERVERONLY
#include "control_client.inc"
#endif

/* Measure a mix of in-memory requests on the actual control entry point.
 * No polling waits, tracing, address formatting, allocations or OS I/O. */
static int sample, replies;
static int bench_read(sys_socket_t fd, byte *buf, int max, struct qsockaddr *from)
{
	static const struct { const char *data; int len; } frames[] = {
		{WIRE(DISCOVER)}, {WIRE(PLAYER)}, {WIRE(RULE)}, {WIRE(CONNECT)},
		{WIRE("\x80\0\0\x0e\1HEXENII\0\4")}
	};
	int i = sample++ % 5;
	*from = client;
	memcpy(buf, frames[i].data, frames[i].len);
	return frames[i].len;
}
static int bench_write(sys_socket_t fd, byte *buf, int len, struct qsockaddr *to)
{
	++replies;
	return len;
}
static void budget(void)
{
	timing = 1;
	net_landrivers[2].initialized = true;
	net_landrivers[2].Read = bench_read;
	net_landrivers[2].Write = bench_write;
	net_activeSockets = &pool[0];
	net_freeSockets = &pool[1];
	pool[0].next = NULL;
	pool[0].driver = net_driverlevel;
	pool[0].addr = client;
	pool[0].connecttime = net_time;
	pool[0].socket = 101;
	clock_t start = clock();
	for (int n = 0; n < 100000; ++n) CHECK(!driver->CheckNewConnections());
	clock_t ticks = clock() - start;
	CHECK(ticks > 0 && sample == 100000 && replies == sample);
	printf("%ld\n", (long)ticks);
}

int main(int count, char **options)
{
	alarm(30);
	CHECK(count == 2);
#ifndef ORIGINAL
	CHECK(H2QSocket_sizeof() == sizeof(qsocket_t));
	CHECK(H2NetLandriver_sizeof() == sizeof(net_landriver_t));
	CHECK(H2NetLandriver_read_offset() == offsetof(net_landriver_t, Read));
#ifndef SERVERONLY
	CHECK(H2PollProcedure_sizeof() == sizeof(PollProcedure));
	CHECK(H2PollProcedure_procedure_offset() == offsetof(PollProcedure, procedure));
	CHECK(H2HostCache_sizeof() == sizeof(hostcache_t));
	CHECK(H2HostCache_addr_offset() == offsetof(hostcache_t, addr));
#endif
#endif
	setup();
	if (!strcmp(options[1], "budget")) {
		budget();
		return 0;
	}
#ifndef ORIGINAL
	if (!strcmp(options[1], "versions")) {
		initialize(4, 0);
		for (int version = 0; version < 256; ++version) {
			frame_t *f = enqueue(client, WIRE(CONNECT));
			f->bytes[f->len - 1] = version;
			qsocket_t *s = receive(1);
			if (s) NET_Close(s);
		}
		CHECK(!net_activeSockets && opens == closes);
		return 0;
	}
#endif
	CHECK(!strcmp(options[1], "trace"));
	lifecycle();
	stats();
	bans();
	requests();
#ifndef SERVERONLY
	connections();
	retry_peer();
	discovery();
	queries();
#else
	driver->Shutdown();
#endif
	CHECK(!net_landrivers[2].initialized && !net_activeSockets && opens == closes);
	return 0;
}
