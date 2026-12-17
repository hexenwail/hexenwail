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
extern const int h2_dgram_debug;
int H2Dgram_JS19 (const qsocket_t *sock);
int H2Dgram_Read (qsocket_t *sock, struct qsockaddr *from);
int H2Dgram_AddrCompare (qsocket_t *sock, struct qsockaddr *from);
int H2Dgram_Write (qsocket_t *sock, int length, struct qsockaddr *to);
const char *H2Dgram_StrAddr (const struct qsockaddr *addr);
unsigned int H2Dgram_ParseIP (const char *text);
const char *H2Dgram_FormatIP (unsigned int ip);
int H2Dgram_IPv4 (const struct qsockaddr *addr, unsigned int *ip);
int H2Dgram_ServerActive (void);
int H2Dgram_Deathmatch (void);
const char *H2Dgram_Map (void);
int H2Dgram_MaxClients (void);
int H2Dgram_ClientActive (int index);
const char *H2Dgram_Player (int index, int *colors, int *frags, qsocket_t **connection);
#ifndef SERVERONLY
void H2Dgram_ReturnMenu (void);
#endif

#endif
