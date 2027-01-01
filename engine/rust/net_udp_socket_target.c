/* Native facts for net_udp_socket.rs, compiled once for either or both drivers.
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#ifdef PLATFORM_WINDOWS
#include "wsaerror.h"
#endif

/* Both drivers pass a 16-byte IPv4 address. Only the family's position and
 * width vary, depending on whether the first byte holds a length. */
COMPILE_TIME_ASSERT(udp_addr_size, sizeof(struct sockaddr_in) == 16);
COMPILE_TIME_ASSERT(udp_addr_family, offsetof(struct sockaddr_in, sin_family) == SA_FAM_OFFSET);
COMPILE_TIME_ASSERT(udp_family_width, sizeof(((struct sockaddr_in *)0)->sin_family) == 2 - SA_FAM_OFFSET);
COMPILE_TIME_ASSERT(udp_addr_port, offsetof(struct sockaddr_in, sin_port) == 2);
COMPILE_TIME_ASSERT(udp_addr_ip, offsetof(struct sockaddr_in, sin_addr) == 4);
COMPILE_TIME_ASSERT(udp_socklen, sizeof(socklen_t) == 4);
COMPILE_TIME_ASSERT(udp_socket_error, SOCKET_ERROR == -1);
COMPILE_TIME_ASSERT(udp_invalid_socket, INVALID_SOCKET == (sys_socket_t)-1);

#ifndef H2W
#ifdef DEBUG_BUILD
const int h2_dgram_debug = 1;
#else
const int h2_dgram_debug = 0;
#endif
#endif

const int NetUDP_FamilyOffset = offsetof(struct sockaddr_in, sin_family);
const int NetUDP_AF_INET = AF_INET;
const int NetUDP_PF_INET = PF_INET;
const int NetUDP_SOCK_DGRAM = SOCK_DGRAM;
const int NetUDP_IPPROTO_UDP = IPPROTO_UDP;
const unsigned long NetUDP_FIONBIO = FIONBIO;
const int NetUDP_EWOULDBLOCK = NET_EWOULDBLOCK;
const int NetUDP_ECONNREFUSED = NET_ECONNREFUSED;
#ifdef PLATFORM_WINDOWS
const int NetUDP_EMSGSIZE = WSAEMSGSIZE;
const int NetUDP_ECONNRESET = WSAECONNRESET;

/* WSAStartup writes version information synchronously. Neither driver
 * reads it later; the serialized host can reuse the native output buffer
 * without sharing the two drivers' startup references. */
WSADATA winsockdata;
int NetUDP_Startup (void)
{
	return WSAStartup(MAKEWORD(1, 1), &winsockdata);
}
#endif

int NetUDP_LastError (void) { return SOCKETERRNO; }
const char *NetUDP_ErrorString (int err) { return socketerror(err); }

#if defined(H2W) || defined(H2W_INTEGRATED)
/* Let the target headers supply the actual fd_set macros and timeval layout,
 * including Winsock's count/array set and BSD's differing suseconds_t. */
int NetUDP_WaitReadable (sys_socket_t fd, long sec, long usec)
{
	fd_set readfds;
	struct timeval timeout;
#ifdef PLATFORM_WINDOWS
	const int nfds = 0; /* ignored by Winsock */
	if (fd == INVALID_SOCKET)
		return SOCKET_ERROR;
#else
	if (fd < 0 || fd >= FD_SETSIZE)
		return SOCKET_ERROR;
	const int nfds = fd + 1;
#endif
	FD_ZERO (&readfds);
	FD_SET (fd, &readfds);
	timeout.tv_sec = sec;
	timeout.tv_usec = usec;
	return selectsocket(nfds, &readfds, NULL, NULL, &timeout);
}
#endif
