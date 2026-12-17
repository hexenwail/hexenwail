/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II datagram boundary. Include after net_defs.h. */
#ifndef H2_NET_DGRM_TARGET_H
#define H2_NET_DGRM_TARGET_H

/* One scratch packet and one set of NET_Stats_f counters, owned by net_dgrm.c. */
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

#endif
