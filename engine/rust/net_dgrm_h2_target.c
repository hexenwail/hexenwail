/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II datagram ABI, from engine/hexen2/net_dgrm.c.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Native socket types, engine-owned storage and target-dependent layouts.
 * The protocol itself lives in net_dgrm_h2.rs and net_dgrm_control.rs.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "net_dgrm_h2_target.h"

h2_dgram_state_t h2_dgram;
#ifdef DEBUG_BUILD
const int h2_dgram_debug = 1;
#else
const int h2_dgram_debug = 0;
#endif

_Static_assert(sizeof(struct qsockaddr) == 16, "QSockAddr storage");
_Static_assert(NET_HEADERSIZE == 8 && MAX_DATAGRAM == 4096 &&
	MAX_DATAGRAM_OLD == 1024 && NET_MAXMESSAGE == 32768, "H2 packet sizes");
_Static_assert(offsetof(h2_dgram_state_t, packetsSent) == NET_DATAGRAMSIZE &&
	sizeof(h2_dgram_state_t) == NET_DATAGRAMSIZE + 24, "H2 datagram state");
_Static_assert(HOSTCACHESIZE == 8 && MAX_CLIENTS == 16 && CVAR_SERVERINFO == 4 &&
	src_command == 1, "H2 control constants");
_Static_assert(sizeof(entvars_t) == 166 * 4 && sizeof(usercmd_t) == 28 &&
	MAX_MSGLEN == 32768 && NUM_SPAWN_PARMS == 16 && NUM_PING_TIMES == 16 &&
	offsetof(client_t, netconnection) == 32, "H2 network client layout");
#ifdef _WIN64
_Static_assert(sizeof(sys_socket_t) == 8 && offsetof(qsocket_t, socket) == 56 &&
	offsetof(qsocket_t, ackSequence) == 72 && offsetof(net_landriver_t, Read) == 80,
	"Win64 driver ABI");
#endif

const char *H2Dgram_StrAddr (const struct qsockaddr *addr)
{
	static char buf[34];
	const byte *p = (const byte *)addr;
	int n;
	for (n = 0; n < 16; n++)
		sprintf (buf + n * 2, "%02x", *p++);
	return buf;
}

int H2Dgram_JS19 (const qsocket_t *sock)
{
#ifndef SERVERONLY
	if (sock == cls.netcon)
		return H2_JSProtocol19 (cl_protocol);
#endif
	return H2_JSProtocol19 (sv_protocol);
}

#define sfunc net_landrivers[sock->landriver]
int H2Dgram_Read (qsocket_t *sock, struct qsockaddr *from)
{
	return sfunc.Read (sock->socket, (byte *)&h2_dgram, NET_DATAGRAMSIZE, from);
}

int H2Dgram_AddrCompare (qsocket_t *sock, struct qsockaddr *from)
{
	int result = sfunc.AddrCompare (from, &sock->addr);
	if (result != 0)
	{
		Con_Printf("Forged packet received\n");
		Con_Printf("Expected: %s\n", H2Dgram_StrAddr (&sock->addr));
		Con_Printf("Received: %s\n", H2Dgram_StrAddr (from));
	}
	return result;
}

int H2Dgram_Write (qsocket_t *sock, int length, struct qsockaddr *to)
{
	return sfunc.Write (sock->socket, (byte *)&h2_dgram, length, to);
}
#undef sfunc

/* Keep sockaddr_in and Winsock's by-value in_addr out of the Rust ABI. */
unsigned int H2Dgram_ParseIP (const char *text) { return inet_addr(text); }
const char *H2Dgram_FormatIP (unsigned int ip)
{
	struct in_addr addr;
	addr.s_addr = ip;
	return inet_ntoa(addr);
}
int H2Dgram_IPv4 (const struct qsockaddr *addr, unsigned int *ip)
{
	struct sockaddr_in in;
	if (addr->qsa_family != AF_INET)
		return 0;
	memcpy (&in, addr, sizeof(in));
	*ip = in.sin_addr.s_addr;
	return 1;
}

int H2Dgram_ServerActive (void) { return sv.active; }
int H2Dgram_Deathmatch (void) { return *sv_globals.deathmatch != 0; }
const char *H2Dgram_Map (void) { return sv.name; }
int H2Dgram_MaxClients (void) { return svs.maxclients; }
int H2Dgram_ClientActive (int index) { return svs.clients[index].active; }
const char *H2Dgram_Player (int index, int *colors, int *frags, qsocket_t **connection)
{
	client_t *client = &svs.clients[index];
	*colors = client->colors;
	*frags = (int)client->edict->v.frags;
	*connection = client->netconnection;
	return client->name;
}

#ifndef SERVERONLY
void H2Dgram_ReturnMenu (void)
{
	Key_SetDest (key_menu);
	m_state = m_return_state;
}
#endif
