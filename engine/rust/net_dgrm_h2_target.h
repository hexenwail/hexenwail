/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II datagram boundary. Include after net_defs.h. */
#ifndef H2_NET_DGRM_TARGET_H
#define H2_NET_DGRM_TARGET_H

/* Shared storage for the datagram data path and net_stats. */
typedef struct {
	unsigned int length, sequence;
	byte data[MAX_DATAGRAM];
	int packetsSent, packetsReSent, packetsReceived;
	int receivedDuplicateCount, shortPacketCount, droppedDatagrams;
} h2_dgram_state_t;

extern h2_dgram_state_t h2_dgram;
_Static_assert(sizeof(struct qsockaddr) == 16, "QSockAddr storage");
_Static_assert(NET_HEADERSIZE == 8 && MAX_DATAGRAM == 4096 &&
	MAX_DATAGRAM_OLD == 1024 && NET_MAXMESSAGE == 32768, "H2 packet sizes");
_Static_assert(offsetof(h2_dgram_state_t, packetsSent) == NET_DATAGRAMSIZE &&
	sizeof(h2_dgram_state_t) == NET_DATAGRAMSIZE + 24, "H2 datagram state");
_Static_assert(HOSTCACHESIZE == 8 && MAX_CLIENTS == 16 && CVAR_SERVERINFO == 4 &&
	src_command == 1, "H2 control constants");
_Static_assert(sizeof(entvars_t) == 166 * 4 && sizeof(usercmd_t) == 28 &&
	MAX_MSGLEN == 32768 && NUM_SPAWN_PARMS == 16 && NUM_PING_TIMES == 16 &&
	sizeof(((client_t *)0)->name) == 32 &&
	offsetof(client_t, netconnection) == 32, "H2 network client layout");
#ifdef _WIN64
_Static_assert(sizeof(sys_socket_t) == 8 && offsetof(qsocket_t, socket) == 56 &&
	offsetof(qsocket_t, ackSequence) == 72 && offsetof(net_landriver_t, Read) == 80,
	"Win64 driver ABI");
#endif
_Static_assert(offsetof(sv_globals_t, deathmatch) == 8 * sizeof(void *), "H2 VM global prefix");

#endif
