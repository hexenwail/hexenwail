/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compile the unmodified reference in its own translation unit: its LAN
 * callbacks and the Rust implementation see the same external engine ABI. */
#define Datagram_Init c_Datagram_Init
#define Datagram_Shutdown c_Datagram_Shutdown
#define Datagram_Listen c_Datagram_Listen
#define Datagram_Close c_Datagram_Close
#define Datagram_CheckNewConnections c_Datagram_CheckNewConnections
#define Datagram_SearchForHosts c_Datagram_SearchForHosts
#define Datagram_Connect c_Datagram_Connect
#define h2_dgram c_h2_dgram
#define h2_dgram_debug c_h2_dgram_debug
#define H2Dgram_JS19 c_H2Dgram_JS19
#define H2Dgram_Read c_H2Dgram_Read
#define H2Dgram_Write c_H2Dgram_Write
#define H2Dgram_AddrCompare c_H2Dgram_AddrCompare
#include "../../../hexen2/net_dgrm.c"

const net_driver_t control_original = {
	.Init = Datagram_Init, .Shutdown = Datagram_Shutdown,
	.Listen = Datagram_Listen, .Close = Datagram_Close,
	.CheckNewConnections = Datagram_CheckNewConnections,
#ifndef SERVERONLY
	.SearchForHosts = Datagram_SearchForHosts, .Connect = Datagram_Connect,
#endif
};
