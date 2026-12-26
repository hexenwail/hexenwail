/* SPDX-License-Identifier: GPL-2.0-or-later
 * Link the untouched C drivers beside their Rust replacements. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#undef __thisfunc__
#define __thisfunc__ (__func__ + 2)
#define net_drivers c_net_drivers
#define net_numdrivers c_net_numdrivers
#define net_landrivers c_net_landrivers
#define net_numlandrivers c_net_numlandrivers
#define winsock_initialized c_winsock_initialized
#define winsockdata c_winsockdata
#define WINS_Init c_WINS_Init
#define WINS_Shutdown c_WINS_Shutdown
#define WINS_Listen c_WINS_Listen
#define WINS_OpenSocket c_WINS_OpenSocket
#define WINS_CloseSocket c_WINS_CloseSocket
#define WINS_Connect c_WINS_Connect
#define WINS_CheckNewConnections c_WINS_CheckNewConnections
#define WINS_Read c_WINS_Read
#define WINS_Write c_WINS_Write
#define WINS_Broadcast c_WINS_Broadcast
#define WINS_MakeSocketBroadcastCapable c_WINS_MakeSocketBroadcastCapable
#define WINS_AddrToString c_WINS_AddrToString
#define WINS_StringToAddr c_WINS_StringToAddr
#define WINS_GetSocketAddr c_WINS_GetSocketAddr
#define WINS_GetNameFromAddr c_WINS_GetNameFromAddr
#define WINS_GetAddrFromName c_WINS_GetAddrFromName
#define WINS_AddrCompare c_WINS_AddrCompare
#define WINS_GetSocketPort c_WINS_GetSocketPort
#define WINS_SetSocketPort c_WINS_SetSocketPort
#include "../../../hexen2/net_win.c"
#include "../../../hexen2/net_wins.c"
