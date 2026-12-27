/* SPDX-License-Identifier: GPL-2.0-or-later
 * Deterministic API boundary and scenario inputs, linked to one driver only.
 * The caller starts a fresh process for each scenario, including fatal exits. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "net_dgrm.h"
#include "net_loop.h"
#include "net_wins.h"
#include <assert.h>
#include <inttypes.h>

extern int winsock_initialized;
extern WSADATA winsockdata;
static net_landriver_t *const lan = net_landrivers;
static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
qboolean isDedicated, tcpipAvailable;
char my_tcpip_address[NET_NAMELEN];
int net_hostport = 26900;

/* The rest of the network stack is shared between the two table variants. */
#ifndef SERVERONLY
int net_activeconnections, net_driverlevel, hostCacheCount;
hostcache_t hostcache[HOSTCACHESIZE];
sizebuf_t net_message;
int Loop_TargetDedicated(void) { return isDedicated; }
int Loop_TargetServerActive(void) { abort(); }
const char *Loop_TargetMapName(void) { abort(); }
int Loop_TargetMaxClients(void) { abort(); }
const char *Loop_TargetHostname(void) { abort(); }
qsocket_t *NET_NewQSocket(void) { abort(); }
void Datagram_SearchForHosts(qboolean x) { abort(); }
qsocket_t *Datagram_Connect(const char *name) { abort(); }
#endif
int Datagram_Init(void) { abort(); }
void Datagram_Listen(qboolean x) { abort(); }
qsocket_t *Datagram_CheckNewConnections(void) { abort(); }
int Datagram_GetMessage(qsocket_t *s) { abort(); }
int Datagram_SendMessage(qsocket_t *s, sizebuf_t *b) { abort(); }
int Datagram_SendUnreliableMessage(qsocket_t *s, sizebuf_t *b) { abort(); }
qboolean Datagram_CanSendMessage(qsocket_t *s) { abort(); }
qboolean Datagram_CanSendUnreliableMessage(qsocket_t *s) { abort(); }
void Datagram_Close(qsocket_t *s) { abort(); }
void Datagram_Shutdown(void) { abort(); }

/* Validate the native ABI and identify every callback by its actual symbol,
 * not an address (ASLR) or just the presence of a non-null function pointer. */
static void tables(void)
{
#ifndef GENERATE
	extern size_t H2NetDriver_sizeof(void), H2NetLandriver_sizeof(void);
	extern size_t H2QSocket_sizeof(void), H2QSockAddr_sizeof(void);
	extern size_t H2NetDriver_init_offset(void), H2NetDriver_shutdown_offset(void);
	extern size_t H2NetLandriver_read_offset(void);
	assert(H2NetDriver_sizeof() == sizeof(net_driver_t));
	assert(H2NetLandriver_sizeof() == sizeof(net_landriver_t));
	assert(H2QSocket_sizeof() == sizeof(qsocket_t));
	assert(H2QSockAddr_sizeof() == sizeof(struct qsockaddr));
	assert(H2NetDriver_init_offset() == offsetof(net_driver_t, Init));
	assert(H2NetDriver_shutdown_offset() == offsetof(net_driver_t, Shutdown));
	assert(H2NetLandriver_read_offset() == offsetof(net_landriver_t, Read));
#endif
	assert(net_numlandrivers == 1);
#ifndef SERVERONLY
	assert(net_numdrivers == 2);
#else
	assert(net_numdrivers == 1);
#endif
	printf("tables %d %d\n", net_numdrivers, net_numlandrivers);
#define DRIVER(i, prefix) do { \
	const net_driver_t *d = &net_drivers[i]; \
	printf("driver %s %d " #prefix "\n", d->name, d->initialized); \
	assert(d->Init == prefix##_Init && d->Listen == prefix##_Listen); \
	assert(d->CheckNewConnections == prefix##_CheckNewConnections); \
	assert(d->QGetMessage == prefix##_GetMessage && d->QSendMessage == prefix##_SendMessage); \
	assert(d->SendUnreliableMessage == prefix##_SendUnreliableMessage); \
	assert(d->CanSendMessage == prefix##_CanSendMessage); \
	assert(d->CanSendUnreliableMessage == prefix##_CanSendUnreliableMessage); \
	assert(d->Close == prefix##_Close && d->Shutdown == prefix##_Shutdown); \
} while (0)
#ifndef SERVERONLY
	DRIVER(0, Loop);
	assert(net_drivers[0].SearchForHosts == Loop_SearchForHosts);
	assert(net_drivers[0].Connect == Loop_Connect);
	assert(net_drivers[1].SearchForHosts == Datagram_SearchForHosts);
	assert(net_drivers[1].Connect == Datagram_Connect);
#endif
	DRIVER(net_numdrivers - 1, Datagram);
#undef DRIVER
	printf("lan %s %d %jx\n", lan->name, lan->initialized, (uintmax_t)lan->controlSock);
	assert(lan->Open_Socket == WINS_OpenSocket);
	assert(lan->Close_Socket == WINS_CloseSocket);
#define LAN(field) assert(net_landrivers[0].field == WINS_##field)
	LAN(Init); LAN(Shutdown); LAN(Listen); LAN(Connect); LAN(CheckNewConnections);
	LAN(Read); LAN(Write); LAN(Broadcast); LAN(AddrToString); LAN(StringToAddr);
	LAN(GetSocketAddr); LAN(GetNameFromAddr); LAN(GetAddrFromName);
	LAN(AddrCompare); LAN(GetSocketPort); LAN(SetSocketPort);
#undef LAN
}

int COM_CheckParm(const char *p)
{
	printf("arg %s\n", p);
	for (int i = 1; i < parms.argc; ++i) if (!strcmp(p, parms.argv[i])) return i;
	return 0;
}
void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	va_list args;
	printf("console %u ", flags);
	va_start(args, fmt); vprintf(fmt, args); va_end(args);
}
void Sys_Error(const char *fmt, ...)
{
	va_list args;
	printf("fatal refs=%d ", winsock_initialized);
	va_start(args, fmt); vprintf(fmt, args); va_end(args);
	putchar('\n');
	exit(71);
}
int q_snprintf(char *dst, size_t len, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt); int n = vsnprintf(dst, len, fmt, args); va_end(args);
	return n;
}

static void bytes(const void *p, int n)
{
	const byte *b = p;
	for (int i = 0; i < n; ++i) printf("%02x", b[i]);
	putchar('\n');
}
static int error, startup_error, hostname_error, lookup_error, reverse_error;
static int socket_error, ioctl_error, bind_error, opt_error, local_error, close_error;
static int recv_result, send_error, recv_error, family = AF_INET;
static uint32_t local_ip;
static INT_PTR (*hook)(void);
static double now;
static int message;
static sys_socket_t next_fd = UINTPTR_MAX / 2 + 42;

int WSAStartup(int version, WSADATA *out)
{
	assert(out == &winsockdata);
	printf("startup %d %d\n", version, startup_error);
	out->version = version;
	return startup_error;
}
int WSACleanup(void) { printf("cleanup refs=%d\n", winsock_initialized); return 0; }
int WSAGetLastError(void) { printf("error %d\n", error); return error; }
void WSASetBlockingHook(INT_PTR (*fn)(void)) { puts("install"); hook = fn; }
void WSAUnhookBlockingHook(void) { puts("unhook"); hook = NULL; error = 1234; }
void WSACancelBlockingCall(void) { puts("cancel"); }
double Sys_DoubleTime(void) { printf("time %.2f\n", now); return now; }
BOOL PeekMessage(MSG *msg, void *w, int a, int b, int flags)
{
	assert(!w && !a && !b && flags == PM_REMOVE);
	printf("peek message %d\n", message); msg->token = message; return message;
}
void TranslateMessage(MSG *msg) { printf("translate %d\n", msg->token); }
void DispatchMessage(MSG *msg) { printf("dispatch %d\n", msg->token); }
int gethostname(char *out, int len)
{
	printf("hostname %d\n", len);
	if ((error = hostname_error)) return -1;
	strcpy(out, "fixture-host"); return 0;
}
static in_addr_t address = htonl(0xc0000211);
static char *addresses[] = { (char *)&address, NULL };
static struct hostent host = { "reverse.example", NULL, AF_INET, 4, addresses };
struct hostent *gethostbyname(const char *name)
{
	printf("resolve %s\n", name);
	if (hook) {
		message = 0; printf("hook %jd\n", (intmax_t)hook());
		now += 2; message = 1; printf("hook %jd\n", (intmax_t)hook());
		now += .25; printf("hook %jd\n", (intmax_t)hook());
	}
	host.h_addrtype = family;
	return (error = lookup_error) ? NULL : &host;
}
struct hostent *gethostbyaddr(const char *p, int n, int type)
{
	printf("reverse %d %d ", n, type); bytes(p, n);
	return reverse_error ? NULL : &host;
}
in_addr_t inet_addr(const char *s)
{
	unsigned a, b, c, d;
	printf("parse %s\n", s);
	if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return INADDR_NONE;
	return htonl(a << 24 | b << 16 | c << 8 | d);
}
char *inet_ntoa(struct in_addr addr)
{
	static char text[16];
	byte *p = (byte *)&addr;
	snprintf(text, sizeof(text), "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
	return text;
}
sys_socket_t socket(int af, int type, int protocol)
{
	printf("socket %d %d %d\n", af, type, protocol);
	return (error = socket_error) ? INVALID_SOCKET : next_fd++;
}
int ioctlsocket(sys_socket_t fd, int cmd, uint32_t *value)
{
	printf("ioctl %jx %x %u\n", (uintmax_t)fd, (unsigned)cmd, *value);
	return (error = ioctl_error) ? -1 : 0;
}
int bind(sys_socket_t fd, const struct sockaddr *addr, int n)
{
	printf("bind %jx ", (uintmax_t)fd); bytes(addr, n);
	return (error = bind_error) ? -1 : 0;
}
int closesocket(sys_socket_t fd)
{
	printf("close %jx\n", (uintmax_t)fd);
	return (error = close_error) ? -1 : 0;
}
int setsockopt(sys_socket_t fd, int level, int key, const char *p, int n)
{
	printf("opt %jx %d %d ", (uintmax_t)fd, level, key); bytes(p, n);
	return (error = opt_error) ? -1 : 0;
}
int getsockname(sys_socket_t fd, struct sockaddr *addr, int *n)
{
	struct sockaddr_in out = { AF_INET, htons(45999), { local_ip }, {0} };
	printf("local %jx %d\n", (uintmax_t)fd, *n);
	if ((error = local_error)) return -1;
	memcpy(addr, &out, sizeof(out)); return 0;
}
int recvfrom(sys_socket_t fd, char *out, int len, int flags, struct sockaddr *from, int *n)
{
	printf("recv %jx %d %d %d %d\n", (uintmax_t)fd, len, flags, !!from, n ? *n : -1);
	if ((error = recv_error)) return -1;
	assert(len >= recv_result);
	memset(out, 0xe7, recv_result);
	if (from) memset(from, 0x36, *n);
	return recv_result;
}
int sendto(sys_socket_t fd, const char *buf, int len, int flags, const struct sockaddr *to, int n)
{
	printf("send %jx %d ", (uintmax_t)fd, flags); bytes(buf, len); bytes(to, n);
	return (error = send_error) ? -1 : len;
}

static sys_socket_t init(int argc, char **argv)
{
	parms.argc = argc; parms.argv = argv;
	sys_socket_t fd = lan->Init();
	printf("init %jx refs=%d available=%d ip=%s\n", (uintmax_t)fd, winsock_initialized, tcpipAvailable, my_tcpip_address);
	return fd;
}
#define INIT(...) init((int)(sizeof((char *[]){"h2", ##__VA_ARGS__}) / sizeof(char *)), (char *[]){"h2", ##__VA_ARGS__})
static void shutdown_driver(void)
{
	lan->Shutdown();
	printf("shutdown refs=%d available=%d\n", winsock_initialized, tcpipAvailable);
}
static void packets(void)
{
	byte buf[8] = {1, 2, 0, 0xff};
	struct qsockaddr addr = {0};
	sys_socket_t fd = INIT();
	assert(fd != INVALID_SOCKET && winsock_initialized == 1);
	assert(lan->CheckNewConnections() == INVALID_SOCKET);
	lan->Listen(true); lan->Listen(true);
	recv_error = NET_EWOULDBLOCK;
	assert(lan->CheckNewConnections() == INVALID_SOCKET);
	recv_error = 0;
	sys_socket_t accept_fd = lan->CheckNewConnections();
	assert(accept_fd != INVALID_SOCKET);
	recv_result = 4;
	assert(lan->CheckNewConnections() == accept_fd);
	printf("connect %d\n", lan->Connect(fd, &addr));
	int errors[] = {0, NET_EWOULDBLOCK, NET_ECONNREFUSED, WSAECONNRESET, WSAEMSGSIZE};
	for (size_t i = 0; i < sizeof(errors)/sizeof(errors[0]); ++i) {
		recv_error = send_error = errors[i];
		printf("read %d\n", lan->Read(accept_fd, buf, sizeof(buf), &addr));
		bytes(buf, sizeof(buf)); bytes(&addr, sizeof(addr));
		printf("write %d\n", lan->Write(fd, buf, 4, &addr));
	}
	send_error = 0; opt_error = 10013;
	assert(lan->Broadcast(fd, buf, 4) == -1);
	opt_error = 0;
	assert(lan->Broadcast(fd, buf, 4) == 4);
	assert(lan->Broadcast(fd, buf, 1) == 1);
	close_error = 10038;
	assert(lan->Close_Socket(fd) == -1);
	close_error = 0;
	assert(lan->Broadcast(accept_fd, buf, 4) == 4);
	lan->Listen(false); lan->Listen(false);
	lan->Listen(true);
	shutdown_driver();
}
static void options(void)
{
	struct qsockaddr addr;
	isDedicated = true;
	sys_socket_t fd = INIT("-ip", "192.0.2.5", "-bindip", "ignored", "-localip", "203.0.113.21");
	local_ip = htonl(0x0a010203);
	lan->GetSocketAddr(fd, &addr); bytes(&addr, sizeof(addr));
	shutdown_driver();
	fd = INIT("-bindip", "198.51.100.7");
	for (int i = 0; i < 3; ++i) {
		if (i == 1) local_ip = htonl(INADDR_LOOPBACK);
		if (i == 2) local_error = 10038;
		memset(&addr, 0xff, sizeof(addr));
		lan->GetSocketAddr(fd, &addr); bytes(&addr, sizeof(addr));
	}
	local_error = 0;
	shutdown_driver();
	INIT("-bindip", "ignored", "-ip"); shutdown_driver();
}
static void lookup(void)
{
	struct qsockaddr addr, other;
	char name[NET_NAMELEN];
	hostname_error = 10050; INIT(); shutdown_driver();
	hostname_error = 0; lookup_error = 11001; INIT(); shutdown_driver();
	lookup_error = 0; family = 23; INIT(); shutdown_driver();
	family = AF_INET; INIT();
	const char *names[] = {"8", "23.8:65535", "1..4", "9.", "3.4.5.6.7:-1", "256", "0000", "4x", "peer", "unknown"};
	for (size_t i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
		memset(&addr, 0xe1, sizeof(addr));
		lookup_error = !strcmp(names[i], "unknown") ? 11001 : 0;
		printf("lookup %s %d ", names[i], lan->GetAddrFromName(names[i], &addr));
		bytes(&addr, sizeof(addr));
	}
	assert(lan->StringToAddr("255.254.253.252:65535", &addr) == 0);
	puts(lan->AddrToString(&addr));
	for (reverse_error = 0; reverse_error <= 1; ++reverse_error) {
		memset(name, 0xe1, sizeof(name));
		assert(lan->GetNameFromAddr(&addr, name) == 0); bytes(name, sizeof(name));
	}
	other = addr;
	assert(lan->AddrCompare(&addr, &other) == 0);
	assert(lan->SetSocketPort(&other, 65539) == 0 && lan->GetSocketPort(&other) == 3);
	assert(lan->AddrCompare(&addr, &other) == 1);
	other.qsa_family++; assert(lan->AddrCompare(&addr, &other) == -1);
	other = addr; other.qsa_data[2] ^= 1; assert(lan->AddrCompare(&addr, &other) == -1);
	shutdown_driver();
}
void run_scenario(const char *s)
{
#ifdef SERVERONLY
	isDedicated = true;
#endif
	if (!strcmp(s, "tables")) tables();
	else if (!strcmp(s, "packets")) packets();
	else if (!strcmp(s, "options")) options();
	else if (!strcmp(s, "lookup")) lookup();
	else if (!strcmp(s, "startup")) {
		assert(INIT("-noudp") == INVALID_SOCKET && winsock_initialized == 0);
		startup_error = 10091; assert(INIT() == INVALID_SOCKET && winsock_initialized == -1);
		startup_error = 0; assert(INIT() == INVALID_SOCKET && winsock_initialized == -1);
	} else if (!strcmp(s, "failures")) {
		socket_error = 10024; INIT(); socket_error = 0;
		ioctl_error = 10038; INIT(); ioctl_error = 0;
		bind_error = 10048; INIT(); bind_error = 0;
		INIT(); INIT(); assert(winsock_initialized == 2);
		shutdown_driver(); shutdown_driver(); assert(winsock_initialized == 0);
	} else if (!strcmp(s, "bad-ip")) INIT("-ip", "invalid");
	else if (!strcmp(s, "bad-local")) INIT("-localip", "255.255.255.255");
	else if (!strcmp(s, "bind-fatal")) {
		INIT("-ip", "203.0.113.1"); bind_error = 10048; lan->Open_Socket(65534);
	} else if (!strcmp(s, "listen-fatal")) {
		INIT(); ioctl_error = 10022; lan->Listen(true);
	} else if (!strcmp(s, "broadcast-fatal")) {
		byte b = 1;
		sys_socket_t fd = INIT();
		lan->Broadcast(fd, &b, 1); lan->Broadcast(fd + 1, &b, 1);
	} else abort();
}
