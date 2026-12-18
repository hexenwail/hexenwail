/* net_main.c -- main networking module
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"

qsocket_t	*net_activeSockets = NULL;
qsocket_t	*net_freeSockets = NULL;
int		net_numsockets = 0;

qboolean	tcpipAvailable = false;

int		net_hostport;
int		DEFAULTnet_hostport = 26900;

char		my_tcpip_address[NET_NAMELEN];

#ifndef SERVERONLY
qboolean	net_listening = false;

qboolean	slistInProgress = false;
qboolean	slistSilent = false;
qboolean	slistLocal = true;
int		hostCacheCount = 0;
hostcache_t	hostcache[HOSTCACHESIZE];
qboolean	net_connect_no_response;

void H2Net_SetMaxClients (int n) { svs.maxclients = n; }
#endif	/* SERVERONLY */

sizebuf_t	net_message;
int		net_activeconnections		= 0;

int		messagesSent			= 0;
int		messagesReceived		= 0;
int		unreliableMessagesSent		= 0;
int		unreliableMessagesReceived	= 0;

cvar_t	net_messagetimeout = {"net_messagetimeout", "300", CVAR_NONE};
cvar_t	hostname = {"hostname", "UNNAMED", CVAR_NONE};

cvar_t	net_allowmultiple = {"net_allowmultiple", "0", CVAR_ARCHIVE};

int		net_driverlevel;

double		net_time;

/* net_main_h2, net_dispatch_h2 and net_lifecycle_h2 own the network
 * logic. Keep target-specific layouts and the client cursor in C. */
int H2Net_Argc (void) { return com_argc; }
const char *H2Net_Argv (int i) { return com_argv[i]; }
int H2Net_MaxClientsLimit (void) { return svs.maxclientslimit; }

int H2Net_BeginClients (void)
{
	host_client = svs.clients;
	return svs.maxclients;
}

void H2Net_NextClient (void) { host_client++; }
qsocket_t *H2Net_HostConnection (void) { return host_client->netconnection; }

