/* SPDX-License-Identifier: GPL-2.0-or-later
 * One provider per executable: the original transports for generation, the
 * Rust ports for replay. Keep the engine ABI, varargs and UDP peer native.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "net_dgrm.h"
#include "net_loop.h"
#include "net_udp.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); abort(); } } while (0)
static char trace[8192];
static size_t used;
static void emit(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(trace + used, sizeof(trace) - used, fmt, ap);
	va_end(ap);
	REQUIRE(n >= 0 && (size_t)n < sizeof(trace) - used);
	used += n;
}

quakeparms_t parms;
quakeparms_t *host_parms = &parms;
int net_hostport = 26900;
char my_tcpip_address[NET_NAMELEN];
qboolean tcpipAvailable;
qboolean isDedicated;
int COM_CheckParm(const char *parm)
{
	for (int i = 1; i < parms.argc; i++)
		if (!strcmp(parms.argv[i], parm)) return i;
	return 0;
}
void Sys_Error(const char *fmt, ...) { fprintf(stderr, "fatal: %s\n", fmt); abort(); }
int q_snprintf(char *dst, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int ret = vsnprintf(dst, size, fmt, ap);
	va_end(ap);
	return ret;
}

/* The original fixture's deterministic DNS answers. Avoid external lookups
 * even when the runner's hostname is not registered. */
struct hostent *gethostbyname(const char *name)
{
	static char host[] = "fixture-host";
	static struct in_addr addr;
	static char *aliases[] = {NULL};
	static char *addresses[] = {(char *)&addr, NULL};
	static struct hostent result = {host, aliases, AF_INET, 4, addresses};
	if (!strcmp(name, "bad-name.invalid")) {
		h_errno = HOST_NOT_FOUND;
		return NULL;
	}
	addr.s_addr = htonl(0xc0000201);
	return &result;
}

#ifdef PLATFORM_OSX
static char skip_message[512];
static int skipped;
#endif
void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	char text[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	REQUIRE(n > 0 && (size_t)n < sizeof(text) && text[n-1] == '\n');
#ifdef PLATFORM_OSX
	/* Bonjour on a real .local host: require both the exact skipped name
	 * and loopback instead of the DNS answer, then use the common record. */
	if (skip_message[0] && !strcmp(text, skip_message)) {
		REQUIRE(!skipped && flags == 270);
		skipped = 1;
		return;
	}
	if (skipped && !strcmp(text, "UDP local address: 127.0.0.1\n")) {
		emit("log %u UDP local address: <host>\n", flags);
		return;
	}
	if (!skipped)
#endif
	if (!strcmp(text, "UDP local address: 192.0.2.1\n")) {
		emit("log %u UDP local address: <host>\n", flags);
		return;
	}
	/* Only substitute the host's exact error string, not the prefix,
	 * severity or newline. A different errno must remain a mismatch. */
	const int errors[] = {EBADF, EADDRINUSE};
	const char *names[] = {"EBADF", "EADDRINUSE"};
	for (int i = 0; i < 2; i++) {
		const char *reason = strerror(errors[i]);
		const char *start = strstr(text, reason);
		if (start && !strcmp(start + strlen(reason), "\n")) {
			emit("log %u %.*s<%s>\n", flags, (int)(start - text), text, names[i]);
			return;
		}
	}
	emit("log %u %s", flags, text);
}

/* Only the identity of these out-of-scope datagram callbacks is observed. */
#define DG(ret, name, args) ret Datagram_##name args { Sys_Error("unexpected Datagram_" #name); }
DG(int, Init, (void))
DG(void, Listen, (qboolean state))
#ifndef SERVERONLY
DG(void, SearchForHosts, (qboolean xmit))
DG(qsocket_t *, Connect, (const char *host))
#endif
DG(qsocket_t *, CheckNewConnections, (void))
DG(int, GetMessage, (qsocket_t *sock))
DG(int, SendMessage, (qsocket_t *sock, sizebuf_t *buf))
DG(int, SendUnreliableMessage, (qsocket_t *sock, sizebuf_t *buf))
DG(qboolean, CanSendMessage, (qsocket_t *sock))
DG(qboolean, CanSendUnreliableMessage, (qsocket_t *sock))
DG(void, Close, (qsocket_t *sock))
DG(void, Shutdown, (void))
#undef DG

#ifndef GENERATE
extern size_t H2QSockAddr_sizeof(void), H2QSocket_sizeof(void);
extern size_t H2QSocket_receiveMessage_offset(void), H2QSocket_driverdata_offset(void);
extern size_t H2HostCache_sizeof(void), H2HostCache_addr_offset(void);
extern size_t H2NetDriver_sizeof(void), H2NetDriver_init_offset(void), H2NetDriver_shutdown_offset(void);
extern size_t H2NetLandriver_sizeof(void), H2NetLandriver_read_offset(void);
static void layouts(void)
{
	REQUIRE(H2QSockAddr_sizeof() == sizeof(struct qsockaddr));
	REQUIRE(H2QSocket_sizeof() == sizeof(qsocket_t));
	REQUIRE(H2QSocket_driverdata_offset() == offsetof(qsocket_t, driverdata));
	REQUIRE(H2QSocket_receiveMessage_offset() == offsetof(qsocket_t, receiveMessage));
#ifndef SERVERONLY
	REQUIRE(H2HostCache_sizeof() == sizeof(hostcache_t));
	REQUIRE(H2HostCache_addr_offset() == offsetof(hostcache_t, addr));
#endif
	REQUIRE(H2NetDriver_sizeof() == sizeof(net_driver_t));
	REQUIRE(H2NetDriver_init_offset() == offsetof(net_driver_t, Init));
	REQUIRE(H2NetDriver_shutdown_offset() == offsetof(net_driver_t, Shutdown));
	REQUIRE(H2NetLandriver_sizeof() == sizeof(net_landriver_t));
	REQUIRE(H2NetLandriver_read_offset() == offsetof(net_landriver_t, Read));
}

/* The Rust sweep supplies the octets and port. Derive even the untouched
 * sockaddr bytes (notably sin_len) from this host's headers. */
int wire_matches(const void *actual, const byte *octets, unsigned short port)
{
	struct sockaddr_in expected;
	memset(&expected, 0xa5, sizeof(expected));
	expected.sin_family = AF_INET;
	expected.sin_port = htons(port);
	memcpy(&expected.sin_addr, octets, 4);
	return !memcmp(actual, &expected, sizeof(expected));
}
#endif

static void tables(void)
{
#ifndef GENERATE
	layouts();
#endif
	emit("counts %d %d\n", net_numdrivers, net_numlandrivers);
#ifdef SERVERONLY
	REQUIRE(net_numdrivers == 1);
#define DRIVER(field, fn) emit(#field " %d\n", d->field == Datagram_##fn)
#else
	REQUIRE(net_numdrivers == 2);
#define DRIVER(field, fn) emit(#field " %d\n", d->field == (i ? Datagram_##fn : Loop_##fn))
#endif
	for (int i = 0; i < net_numdrivers; i++) {
		const net_driver_t *d = &net_drivers[i];
		emit("driver %s %d\n", d->name, d->initialized);
		DRIVER(Init, Init); DRIVER(Listen, Listen);
#ifndef SERVERONLY
		DRIVER(SearchForHosts, SearchForHosts); DRIVER(Connect, Connect);
#endif
		DRIVER(CheckNewConnections, CheckNewConnections); DRIVER(QGetMessage, GetMessage);
		DRIVER(QSendMessage, SendMessage); DRIVER(SendUnreliableMessage, SendUnreliableMessage);
		DRIVER(CanSendMessage, CanSendMessage); DRIVER(CanSendUnreliableMessage, CanSendUnreliableMessage);
		DRIVER(Close, Close); DRIVER(Shutdown, Shutdown);
	}
#undef DRIVER
	REQUIRE(net_numlandrivers == 1);
	const net_landriver_t *l = &net_landrivers[0];
	emit("land %s %d %d\n", l->name, l->initialized, l->controlSock);
#define LAND_AS(field, fn) emit(#field " %d\n", l->field == UDP_##fn)
#define LAND(field) LAND_AS(field, field)
	LAND(Init); LAND(Shutdown); LAND(Listen);
	LAND_AS(Open_Socket, OpenSocket); LAND_AS(Close_Socket, CloseSocket);
	LAND(Connect); LAND(CheckNewConnections); LAND(Read); LAND(Write);
	LAND(Broadcast); LAND(AddrToString); LAND(StringToAddr); LAND(GetSocketAddr);
	LAND(GetNameFromAddr); LAND(GetAddrFromName); LAND(AddrCompare);
	LAND(GetSocketPort); LAND(SetSocketPort);
#undef LAND
#undef LAND_AS
}

#ifndef SERVERONLY
#ifdef GENERATE
client_static_t cls;
#else
int H2Dgram_ServerActive(void) { return sv.active; }
const char *H2Dgram_Map(void) { return sv.name; }
int H2Dgram_MaxClients(void) { return svs.maxclients; }
#endif
server_t sv;
server_static_t svs;
cvar_t hostname = {"hostname", "UNNAMED", CVAR_NONE};
int net_activeconnections = 3, net_driverlevel;
int hostCacheCount;
hostcache_t hostcache[HOSTCACHESIZE];
sizebuf_t net_message;
static byte message_buf[NET_MAXMESSAGE];
static qsocket_t pool[4];
static int next_socket;
qsocket_t *NET_NewQSocket(void)
{
	if (next_socket == 4) return NULL;
	return &pool[next_socket++];
}
void SZ_Clear(sizebuf_t *buf) { buf->cursize = 0; }
void SZ_Write(sizebuf_t *buf, const void *data, int len)
{
	REQUIRE(len >= 0 && len <= buf->maxsize - buf->cursize);
	memcpy(buf->data + buf->cursize, data, (size_t)len);
	buf->cursize += len;
}
static void bytes(const char *label, const void *data, int n)
{
	const byte *p = data;
	emit("%s %d ", label, n);
	for (int i = 0; i < n; i++) emit("%02x", p[i]);
	emit("\n");
}
static void loopback(void)
{
	byte payload[] = "loop-hello";
	sizebuf_t data = {0};
	data.data = payload;
	data.cursize = sizeof(payload) - 1;
	data.maxsize = sizeof(payload);
	strcpy(sv.name, "demo1");
	sv.active = 1;
	svs.maxclients = 8;
	net_message.data = message_buf;
	net_message.maxsize = sizeof(message_buf);
	emit("init %d\n", Loop_Init());
	Loop_SearchForHosts(false);
	emit("cache %d %s %s %s %d %d\n", hostCacheCount, hostcache[0].name,
		hostcache[0].map, hostcache[0].cname, hostcache[0].users, hostcache[0].maxusers);
	REQUIRE(Loop_Connect("elsewhere") == NULL);
	qsocket_t *client = Loop_Connect("local");
	REQUIRE(client != NULL);
	qsocket_t *server = Loop_CheckNewConnections();
	REQUIRE(server != NULL && Loop_CheckNewConnections() == NULL);
	emit("connected %s %s\n", client->address, server->address);
	emit("reliable %d\n", Loop_SendMessage(client, &data));
	emit("can-send %d\n", client->canSend);
	REQUIRE((size_t)server->receiveMessageLength <= sizeof(server->receiveMessage));
	bytes("frame", server->receiveMessage, server->receiveMessageLength);
	emit("receive %d\n", Loop_GetMessage(server));
	bytes("payload", net_message.data, net_message.cursize);
	emit("can-send %d\n", client->canSend);
	emit("unreliable %d\n", Loop_SendUnreliableMessage(server, &data));
	emit("receive %d\n", Loop_GetMessage(client));
	bytes("payload", net_message.data, net_message.cursize);
	Loop_Close(client);
	emit("closed %d\n", Loop_CanSendMessage(server));
	Loop_Close(server);
	Loop_Shutdown();
}

static void udp_init(void)
{
	char *args[] = {"harness", "-noifscan", "-ip", "127.0.0.1", "-localip", "127.0.0.1", NULL};
	parms.argc = 6;
	parms.argv = args;
	net_hostport = 0;
#ifdef PLATFORM_OSX
	char host[MAXHOSTNAMELEN];
	REQUIRE(gethostname(host, sizeof(host)) == 0);
	host[sizeof(host)-1] = 0;
	const char *suffix = strstr(host, ".local");
	if (suffix && !suffix[6])
		snprintf(skip_message, sizeof(skip_message), "UDP: skipping hostname lookup for %s\n", host);
#endif
	int fd = UDP_Init();
	REQUIRE(fd != INVALID_SOCKET);
#ifdef PLATFORM_OSX
	REQUIRE(skipped == !!skip_message[0]);
#endif
	emit("available %d %s\n", tcpipAvailable, my_tcpip_address);
	struct qsockaddr addr = {0};
	struct sockaddr_in actual;
	emit("socket-address %d\n", UDP_GetSocketAddr(fd, &addr));
	memcpy(&actual, &addr, sizeof(actual));
	REQUIRE(UDP_GetSocketPort(&addr) > 0);
	REQUIRE(actual.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
	UDP_Listen(true);
	UDP_Listen(false);
	UDP_Shutdown();
	REQUIRE(fcntl(fd, F_GETFD) == -1 && errno == EBADF);
}

static void udp_address_edges(void)
{
	struct qsockaddr a = {0}, b = {0};
	struct sockaddr_in wire;
	emit("long %d\n", UDP_StringToAddr("127.255.254.253:65535", &a));
	emit("address %s\n", UDP_AddrToString(&a));
	REQUIRE(UDP_GetSocketPort(&a) == 65535);
	emit("high-port %d\n", UDP_SetSocketPort(&a, 32769));
	memcpy(&wire, &a, sizeof(wire));
	REQUIRE(wire.sin_family == AF_INET && wire.sin_port == htons(32769));
	emit("address %s\n", UDP_AddrToString(&a));
	emit("wrap %d\n", UDP_SetSocketPort(&a, 65536));
	REQUIRE(UDP_GetSocketPort(&a) == 0);
	REQUIRE(UDP_GetAddrFromName("254.255", &b) == 0);
	emit("partial %s\n", UDP_AddrToString(&b));
	REQUIRE(UDP_GetSocketPort(&b) == net_hostport);
	REQUIRE(UDP_AddrCompare(&a, &b) == -1);
	b = a;
	b.qsa_family = AF_UNSPEC;
	REQUIRE(UDP_AddrCompare(&a, &b) == -1);
}

static void udp(void)
{
	struct qsockaddr a = {0}, b = {0};
	udp_address_edges();
	emit("parse %d\n", UDP_StringToAddr("127.0.0.1:26000", &a));
	emit("address %s %d\n", UDP_AddrToString(&a), UDP_GetSocketPort(&a));
	emit("bad-name %d\n", UDP_GetAddrFromName("bad-name.invalid", &b));
	emit("bad-octet %d\n", UDP_GetAddrFromName("999", &b));
	emit("name %d\n", UDP_GetAddrFromName("127.0.0.1:26001", &b));
	emit("address %s\n", UDP_AddrToString(&b));
	emit("different-port %d\n", UDP_AddrCompare(&a, &b));
	UDP_SetSocketPort(&b, 26000);
	emit("same-port %d\n", UDP_AddrCompare(&a, &b));
	byte bad[] = "x";
	emit("bad-read %d\n", UDP_Read(-1, bad, 1, &a));
	emit("bad-write %d\n", UDP_Write(-1, bad, 1, &a));
	emit("bad-broadcast %d\n", UDP_Broadcast(-1, bad, 1));
	int fd = UDP_OpenSocket(0);
	REQUIRE(fd != INVALID_SOCKET);
	int flags = fcntl(fd, F_GETFL);
	REQUIRE(flags != -1 && (flags & O_NONBLOCK));
	struct sockaddr_in actual;
	socklen_t len = sizeof(actual);
	REQUIRE(getsockname(fd, (struct sockaddr *)&actual, &len) == 0);
	REQUIRE(UDP_OpenSocket(ntohs(actual.sin_port)) == INVALID_SOCKET);
	emit("connect %d\n", UDP_Connect(fd, &a));
	emit("empty %d\n", UDP_Read(fd, bad, 1, &a));

	/* Plain C peer, never a second call to UDP_Write. */
	int peer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	struct sockaddr_in peer_addr = {0}, target = {0}, sender = {0};
	peer_addr.sin_family = AF_INET;
	peer_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(peer >= 0 && bind(peer, (struct sockaddr *)&peer_addr, sizeof(peer_addr)) == 0);
	len = sizeof(peer_addr);
	REQUIRE(getsockname(peer, (struct sockaddr *)&peer_addr, &len) == 0);
	target.sin_family = AF_INET;
	target.sin_port = actual.sin_port;
	target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	byte outgoing[] = "Rust or C -> peer", incoming[] = "peer -> Rust or C";
	struct qsockaddr dest;
	memcpy(&dest, &peer_addr, sizeof(dest));
	emit("write %d\n", UDP_Write(fd, outgoing, sizeof(outgoing)-1, &dest));
	byte buf[128];
	struct timeval tv = {.tv_sec = 1};
	REQUIRE(setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0);
	len = sizeof(sender);
	int got = (int)recvfrom(peer, buf, sizeof(buf), 0, (struct sockaddr *)&sender, &len);
	REQUIRE(got == sizeof(outgoing)-1 && sender.sin_port == actual.sin_port);
	REQUIRE(sender.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
	bytes("peer", buf, got);
	byte binary[] = {0, 0xff, 0x80, 0, 1};
	REQUIRE(sendto(peer, binary, sizeof(binary), 0, (struct sockaddr *)&target,
		sizeof(target)) == sizeof(binary));
	REQUIRE(sendto(peer, incoming, sizeof(incoming)-1, 0, (struct sockaddr *)&target,
		sizeof(target)) == sizeof(incoming)-1);
	struct qsockaddr from = {0};
	got = 0;
	for (int retries = 0; retries < 100 && !got; retries++) {
		got = UDP_Read(fd, buf, sizeof(binary)-1, &from);
		if (!got) usleep(1000);
	}
	REQUIRE(got == sizeof(binary)-1 && !memcmp(buf, binary, sizeof(binary)-1));
	bytes("truncated", buf, got);
	got = UDP_Read(fd, buf, sizeof(buf), &from);
	REQUIRE(got == sizeof(incoming)-1 && !memcmp(buf, incoming, sizeof(incoming)-1));
	bytes("following", buf, got);
	REQUIRE(UDP_GetSocketPort(&from) == ntohs(peer_addr.sin_port));
	memcpy(&sender, &from, sizeof(sender));
	REQUIRE(sender.sin_addr.s_addr == peer_addr.sin_addr.s_addr);
	REQUIRE(UDP_Read(fd, buf, sizeof(buf), &from) == 0);
	close(peer);
	UDP_CloseSocket(fd);
}
#endif

const char *observe(const char *name)
{
	alarm(60);
	parms.argc = 1;
#ifdef SERVERONLY
	REQUIRE(!strcmp(name, "dedicated"));
	tables();
#else
	if (!strcmp(name, "tables")) tables();
	else if (!strcmp(name, "loopback")) loopback();
	else if (!strcmp(name, "udp")) udp();
	else if (!strcmp(name, "init")) udp_init();
	else abort();
#endif
	alarm(0);
	return trace;
}

#ifdef GENERATE
int main(int argc, char **argv)
{
	REQUIRE(argc == 2);
	return fputs(observe(argv[1]), stdout) < 0;
}
#endif
