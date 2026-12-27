/* SPDX-License-Identifier: GPL-2.0-or-later
 * A deterministic Winsock API in place of the host's POSIX sockets. All
 * engine headers, including the actual driver tables, stay in the build. */
#ifndef TEST_WINSOCK_H
#define TEST_WINSOCK_H
#ifdef TEST_SOCKET_TARGET
#define PLATFORM_WINDOWS 1
#endif

#define SA_FAM_OFFSET 0
#define AF_INET 2
#define PF_INET AF_INET
#define SOCK_DGRAM 2
#define IPPROTO_UDP 17
#define MSG_PEEK 2
#define FIONBIO ((int)0x8004667e)
#define SOL_SOCKET 0xffff
#define SO_BROADCAST 0x20
#define INADDR_LOOPBACK 0x7f000001u
#define INADDR_BROADCAST UINT32_MAX
#define INADDR_NONE UINT32_MAX
#define INADDR_ANY 0
#define INVALID_SOCKET UINTPTR_MAX
#define SOCKET_ERROR (-1)
#define SOCKETERRNO WSAGetLastError()
#define NET_EWOULDBLOCK 10035
#define NET_ECONNREFUSED 10061
#define WSAEMSGSIZE 10040
#define WSAECONNRESET 10054
#define socketerror(e) __WSAE_StrError(e)
#undef MAXHOSTNAMELEN
#define MAXHOSTNAMELEN 256
#define MAKEWORD(a,b) ((a) | ((b) << 8))
#define PASCAL
#define FAR
#define FALSE 0
#define PM_REMOVE 1
#define socklen_t int
#define u_long uint32_t
#define htons(v) __builtin_bswap16(v)
#define htonl(v) __builtin_bswap32(v)
#define ntohs(v) htons(v)
#define ntohl(v) htonl(v)

typedef uintptr_t sys_socket_t;
typedef intptr_t INT_PTR;
typedef int BOOL;
typedef struct { int token; } MSG;
typedef struct { int version; } WSADATA;
typedef uint32_t in_addr_t;
struct in_addr { in_addr_t s_addr; };
struct sockaddr { short family; char data[14]; };
struct sockaddr_in {
	short sin_family;
	uint16_t sin_port;
	struct in_addr sin_addr;
	char sin_zero[8];
};
struct hostent {
	char *h_name, **h_aliases;
	short h_addrtype, h_length;
	char **h_addr_list;
};
int WSAStartup(int, WSADATA *);
int WSACleanup(void);
int WSAGetLastError(void);
void WSASetBlockingHook(INT_PTR (*)(void));
void WSAUnhookBlockingHook(void);
void WSACancelBlockingCall(void);
BOOL PeekMessage(MSG *, void *, int, int, int);
void TranslateMessage(MSG *);
void DispatchMessage(MSG *);
/* Avoid glibc's size_t prototype; Rust imports the Winsock symbol directly. */
#define gethostname test_gethostname
#ifdef __APPLE__
int gethostname(char *, int) __asm__("_gethostname");
#else
int gethostname(char *, int) __asm__("gethostname");
#endif
struct hostent *gethostbyname(const char *);
struct hostent *gethostbyaddr(const char *, int, int);
char *inet_ntoa(struct in_addr);
in_addr_t inet_addr(const char *);
sys_socket_t socket(int, int, int);
int ioctlsocket(sys_socket_t, int, uint32_t *);
int bind(sys_socket_t, const struct sockaddr *, int);
int closesocket(sys_socket_t);
int setsockopt(sys_socket_t, int, int, const char *, int);
int getsockname(sys_socket_t, struct sockaddr *, int *);
int recvfrom(sys_socket_t, char *, int, int, struct sockaddr *, int *);
int sendto(sys_socket_t, const char *, int, int, const struct sockaddr *, int);
#endif
