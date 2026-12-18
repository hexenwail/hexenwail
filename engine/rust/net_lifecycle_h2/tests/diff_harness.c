/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise each lifecycle against the same driver script, socket allocator,
 * dispatch, poll queue, target accessors and command-line parser. */
#include "net_main.c"
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "lifecycle %s:%d: %s\n", __func__, __LINE__, #x); exit(1); \
} } while (0)
#define TRACE(...) do { if (!timing) printf(__VA_ARGS__); } while (0)

#ifdef SERVERONLY
#define listening true
#else
#define listening net_listening
extern void H2Net_PrintSlist(void);
#endif
#define dfunc net_drivers[net_driverlevel]
#define NET_Init c_NET_Init
#define NET_Shutdown c_NET_Shutdown
#define NET_Slist_f c_NET_Slist_f
#define NET_SlistSort c_NET_SlistSort
#define NET_SlistPrintServer c_NET_SlistPrintServer
#define NET_SlistPrintServerName c_NET_SlistPrintServerName
#define H2Net_PrintSlist c_H2Net_PrintSlist
#undef __thisfunc__
#define __thisfunc__ (__func__ + 2)
#include "original.c"
#undef NET_Init
#undef NET_Shutdown
#undef NET_Slist_f
#undef NET_SlistSort
#undef NET_SlistPrintServer
#undef NET_SlistPrintServerName
#undef H2Net_PrintSlist

typedef struct {
	void (*init)(void), (*shutdown)(void);
#ifndef SERVERONLY
	void (*slist)(void), (*sort)(void), (*print)(void);
	const char *(*row)(int), *(*address)(int);
#endif
} api_t;
static const api_t original = {
	c_NET_Init, c_NET_Shutdown,
#ifndef SERVERONLY
	c_NET_Slist_f, c_NET_SlistSort, c_H2Net_PrintSlist,
	c_NET_SlistPrintServer, c_NET_SlistPrintServerName
#endif
};
static const api_t rust = {
	NET_Init, NET_Shutdown,
#ifndef SERVERONLY
	NET_Slist_f, NET_SlistSort, H2Net_PrintSlist, NET_SlistPrintServer, NET_SlistPrintServerName
#endif
};
static const api_t *api;

static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
server_static_t svs;
server_t sv;
#ifndef SERVERONLY
client_static_t cls;
net_landriver_t net_landrivers[] = {{.name = "UDP"}, {.name = "Long service name"}};
#endif
static qsocket_t pool[5];
static unsigned pending_closes;
static byte buffer[NET_MAXMESSAGE];
static int timing, allocated, samples, failures, registrations;
static double now;

void Sys_Error(const char *fmt, ...)
{
	va_list args;
	printf("error at driver=%d: ", net_driverlevel);
	va_start(args, fmt);
	vprintf(fmt, args);
	va_end(args);
	putchar('\n');
	exit(7);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list args;
	if (timing) return;
	printf("print %u: ", flags);
	va_start(args, fmt);
	vprintf(fmt, args);
	va_end(args);
}

double Sys_DoubleTime(void)
{
	++samples;
	TRACE("clock %.3f\n", now);
	return now;
}

void *Hunk_AllocName(int size, const char *name)
{
	CHECK(size == sizeof(qsocket_t) && allocated < 5);
	TRACE("allocate %s %d %.3f\n", name, allocated, net_time);
	return &pool[allocated++];
}

void SZ_Init(sizebuf_t *buf, byte *data, int length)
{
	CHECK(buf == &net_message && !data && length == NET_MAXMESSAGE);
	TRACE("message %d\n", length);
	*buf = (sizebuf_t){.data = buffer, .maxsize = length};
}

void Cvar_RegisterVariable(cvar_t *var)
{
	static cvar_t *const vars[] = {&net_messagetimeout, &hostname, &net_allowmultiple};
	CHECK(registrations < 3 && var == vars[registrations++]);
	TRACE("register %s=%s flags=%u\n", var->name, var->string, var->flags);
}

static int slot(const qsocket_t *s) { return s ? (int)(s - pool) : -1; }

static void event(const char *name, int id, int arg)
{
	CHECK(id == net_driverlevel);
	TRACE("%s %d %d initialized=%d listen=%d port=%d time=%.3f\n",
	      name, id, arg, net_drivers[id].initialized, listening, net_hostport, net_time);
}

static void close_socket(qsocket_t *sock)
{
	if (!timing) {
		unsigned bit = 1u << slot(sock);
		CHECK(pending_closes & bit);
		pending_closes &= ~bit;
	}
	TRACE("close %d driver=%d cursor=%d next=%d time=%.3f\n", slot(sock), sock->driver,
	      net_driverlevel, slot(sock->next), net_time);
}

#ifndef SERVERONLY
static int found;
static void search(int id, qboolean transmit)
{
	event("search", id, transmit);
	if (!transmit && id == 2 && hostCacheCount < found)
		++hostCacheCount;
}
#define SEARCH(id) static void search##id(qboolean xmit) { search(id, xmit); }
#define HOSTS(id) .SearchForHosts = search##id,
#else
#define SEARCH(id)
#define HOSTS(id)
#endif
#define CALLBACKS(id) \
static int init##id(void) { event("init", id, failures); return (failures & (1 << id)) ? -1 : id; } \
static void listen##id(qboolean on) { event("listen", id, on); } \
static void shutdown##id(void) { \
	CHECK(!net_activeSockets && !pending_closes); \
	event("shutdown", id, 0); \
} \
SEARCH(id)
CALLBACKS(0)
CALLBACKS(1)
CALLBACKS(2)
#define DRIVER(id) { .name = "driver-" #id, .Init = init##id, .Listen = listen##id, \
	HOSTS(id) .Shutdown = shutdown##id, .Close = close_socket }
const int net_numdrivers = 3;
net_driver_t net_drivers[] = { DRIVER(0), DRIVER(1), DRIVER(2) };

#ifndef SERVERONLY
static const char *names[4], *arg;
static xcommand_t commands[4];
static int numcommands, nargs;

void Cmd_AddCommand(const char *name, xcommand_t handler)
{
	CHECK(numcommands < 4 && handler);
	TRACE("register command %s\n", name);
	names[numcommands] = name;
	commands[numcommands++] = handler;
}
int Cmd_Argc(void) { return nargs; }
const char *Cmd_Argv(int i) { CHECK(i == 1 && nargs == 2); return arg; }
void Cbuf_AddText(const char *text)
{
	TRACE("queue port=%d max=%d: %s", net_hostport, svs.maxclients, text);
}
void Cvar_Set(const char *name, const char *value)
{
	TRACE("set max=%d %s=%s\n", svs.maxclients, name, value);
}

static void command(const char *name, int argc, const char *value)
{
	nargs = argc;
	arg = value;
	for (int i = 0; i < numcommands; ++i) {
		if (strcmp(name, names[i])) continue;
		TRACE("command %s argc=%d %s\n", name, argc, value);
		commands[i]();
		TRACE("state %d %d %d %d %d\n", listening, svs.maxclients, net_hostport,
		      DEFAULTnet_hostport, net_driverlevel);
		return;
	}
	CHECK(0);
}

static void test_commands(void)
{
	command("listen", 1, "");
	command("maxplayers", 3, "");
	command("port", 1, "");
	command("port", 2, "0");
	command("port", 2, "65535");
	command("port", 2, "1");
	command("maxplayers", 2, "8");
	command("listen", 2, "-2");
	command("port", 2, "65534");
	command("maxplayers", 2, "2players");
	sv.active = true;
	command("maxplayers", 2, "1");
	sv.active = false;
	command("maxplayers", 2, "-3");
	command("listen", 2, "off");
	command("maxplayers", 2, "1");
}

static void populate(void)
{
	static const char *const labels[HOSTCACHESIZE] = {
		"Tower", "Tower", "Cellar", "cellar", "A", "Z", "A", "Long server 123"
	};
	for (int i = 0; i < HOSTCACHESIZE; ++i) {
		hostcache_t *h = &hostcache[i];
		strcpy(h->name, labels[i]);
		strcpy(h->map, "long map name");
		snprintf(h->cname, sizeof(h->cname), "addr-%d", i);
		h->driver = i ? 2 : 0;
		h->ldriver = i % 2;
		h->users = i + 1;
		h->maxusers = i == 1 ? 0 : 16;
		memset(&h->addr, i, sizeof(h->addr));
	}
}

static void discovery(int count, int silent, int local, double first)
{
	found = count;
	slistSilent = silent;
	slistLocal = local;
	hostCacheCount = HOSTCACHESIZE;
	command("slist", 1, "");
	CHECK(slistInProgress && !hostCacheCount);
	api->slist(); /* no second queue insertion while the search is running */
	double start = now;
	for (int i = 0; i <= 12; ++i) {
		now = start + first + i * 0.125;
		NET_Poll();
		TRACE("poll %d %d %d %d %d %d\n", samples, hostCacheCount, slistInProgress,
		      slistSilent, slistLocal, net_driverlevel);
		if (!slistInProgress) break;
	}
	CHECK(!slistInProgress && !slistSilent && slistLocal && hostCacheCount == count);
	api->print(); /* connection failure displays even a silent search */
}

static void test_discovery(void)
{
	populate();
	discovery(0, 0, 1, 0.0);
	discovery(3, 0, 0, 0.5);
	discovery(2, 1, 1, 0.0);
	hostCacheCount = 0;
	api->sort();
	hostCacheCount = HOSTCACHESIZE;
	const char *row = api->row(0);
	CHECK(*row && !*api->row(-1) && !*api->row(hostCacheCount));
	printf("saved row: %s", row);
	api->sort();
	for (int i = -1; i <= hostCacheCount; ++i) {
		const char *address = api->address(i);
		const char *text = api->row(i);
		printf("row %d [%s] [%s]\n", i, address, text);
		if (i >= 0 && i < hostCacheCount) {
			CHECK(row == text && address == hostcache[i].cname);
			CHECK((unsigned char)hostcache[i].addr.qsa_data[0] == hostcache[i].users - 1);
		}
	}
}
#endif

static void begin(char **argv, int fail, int dedicated)
{
	parms.argc = 0;
	while (argv[parms.argc]) ++parms.argc;
	parms.argv = argv;
	now = 100.0;
	allocated = samples = registrations = 0;
	failures = fail;
	net_activeSockets = net_freeSockets = NULL;
	svs.maxclientslimit = 4;
	svs.maxclients = 3;
	net_driverlevel = 9;
#ifndef SERVERONLY
	numcommands = 0;
	cls.state = dedicated ? ca_dedicated : ca_disconnected;
#endif
	api->init();
	TRACE("started drivers=%d/%d/%d cursor=%d port=%d/%d slots=%d/%d listen=%d\n",
	      net_drivers[0].initialized, net_drivers[1].initialized, net_drivers[2].initialized,
	      net_driverlevel, net_hostport, DEFAULTnet_hostport, allocated, net_numsockets, listening);
}

static void lists(void)
{
	printf("lists active=%d free=%d cursor=%d clocks=%d", slot(net_activeSockets),
	       slot(net_freeSockets), net_driverlevel, samples);
	for (int i = 0; i < allocated; ++i)
		printf(" %d:%d/%d", i, pool[i].disconnected, slot(pool[i].next));
	for (int d = 0; d < net_numdrivers; ++d) printf(" init=%d", net_drivers[d].initialized);
	putchar('\n');
}

static void finish(int active)
{
	net_driverlevel = 2;
	for (int i = 0; i < active; ++i) {
		qsocket_t *sock = NET_NewQSocket();
		CHECK(sock);
		pending_closes |= 1u << slot(sock);
	}
	CHECK(net_freeSockets);
	now += 1.0;
	lists();
	api->shutdown();
	lists();
	CHECK(!net_activeSockets && !pending_closes);
	api->shutdown();
	lists();
}

static void compare(void)
{
	begin((char *[]){"game", NULL}, 2, 0);
#ifndef SERVERONLY
	test_commands();
	test_discovery();
#endif
	finish(3);
	strcpy(my_tcpip_address, "192.0.2.1");
	begin((char *[]){"game", "-udpport", "22000", "-port", "23000", "-listen", NULL}, 1, 0);
	finish(1);
	begin((char *[]){"game", "-udpport", "-47", NULL}, 0, 0);
	finish(0);
#ifndef SERVERONLY
	listening = false;
	begin((char *[]){"game", NULL}, 7, 0); /* offline graphical client */
	finish(0);
#endif
	begin((char *[]){"game", "-port", NULL}, 3, 1);
	finish(2);
}

static clock_t timed(const api_t *impl)
{
	api = impl;
	timing = 1;
	char *args[] = {"game", "-port", "26900", "-listen", NULL};
#ifndef SERVERONLY
	populate();
	found = HOSTCACHESIZE;
	const int iterations = 12000;
#else
	const int iterations = 100000;
#endif
	clock_t start = clock();
	for (int i = 0; i < iterations; ++i) {
		begin(args, 2, 0);
#ifndef SERVERONLY
		command("maxplayers", 2, "4");
		command("port", 2, "26901");
		api->slist();
		for (int j = 0; j <= 12; ++j, now += 0.125) NET_Poll();
		CHECK(hostCacheCount == HOSTCACHESIZE && !slistInProgress);
		hostcache_t temp = hostcache[0];
		hostcache[0] = hostcache[HOSTCACHESIZE - 1];
		hostcache[HOSTCACHESIZE - 1] = temp;
		api->sort();
		api->row(i % HOSTCACHESIZE);
#endif
		net_driverlevel = 2;
		NET_NewQSocket();
		api->shutdown();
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
	printf("H2 lifecycle CPU: %.2fx C (limit 2x)\n", (double)rs / c);
	CHECK(rs <= 2 * c);
}

int main(int argc, char **argv)
{
	alarm(15);
	CHECK(argc == 2 || argc == 3);
	if (!strcmp(argv[1], "budget")) {
		budget();
		return 0;
	}
	api = !strcmp(argv[1], "c") ? &original : &rust;
	if (argc == 3) {
		begin((char *[]){"game", "-udpport", NULL}, 7, 1);
		return 1;
	}
	compare();
	return 0;
}
