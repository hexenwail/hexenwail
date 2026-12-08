/* sv_main_hw_target.c -- the facts engine/rust/src/sv_main_hw.rs needs from
 * hwsv's own headers, and the server globals it reads.  See
 * sv_main_hw_target.h.  Nothing here is game logic: each value is an
 * offsetof, a sizeof, a header constant or a global read as it stands.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_main_hw_target.h"

#define C(member)	offsetof (client_t, member)
#define V(member)	offsetof (entvars_t, member)

const sv_main_hw_facts_t SvMainHw_TargetFacts =
{
	C(state), C(portals), C(userid), C(userinfo),
	C(edict), C(name), C(playerclass), C(siege_team),
	C(next_playerclass), C(messagelevel),
	C(connection_started), C(old_frags), C(frames),
	C(netchan.rate), sizeof (client_t),
	sizeof (((client_t *) 0)->name), sizeof (((client_t *) 0)->userinfo),
	sizeof (client_frame_t), offsetof (client_frame_t, ping_time),
	offsetof (edict_t, v), V(level), V(health), V(next_playerclass),
	offsetof (netadr_t, ip),
	C(spectator),
	offsetof (server_static_t, info), offsetof (server_static_t, logsequence),
	offsetof (server_static_t, logtime), offsetof (server_static_t, log),
	offsetof (server_static_t, log_buf),
	sizeof (sizebuf_t), sizeof (svs.log_buf[0]),
	C(netchan.message), C(netchan.last_received), C(download),
	V(frags), V(puzzle_inv1),
	cs_spawned, MAX_CLIENTS, UPDATE_BACKUP, MAX_INFO_STRING,
	DM_SIEGE, CLASS_PALADIN, CLASS_DEMON, MAX_PLAYER_CLASS,
	svc_updatedminfo, svc_updatesiegeinfo, svc_updatesiegeteam,
	svc_updatesiegelosses, svc_time, svc_updateping,
	svc_updateentertime, svc_updateuserinfo,
	_PRINT_NORMAL, FS_USERDIR, A2C_PRINT,
	cs_connected, _PRINT_DEVEL, RD_PACKET, src_command,
	A2A_PING, A2A_ACK, A2A_NACK, A2S_ECHO, MAX_DATAGRAM,
	cs_free, cs_zombie, svc_disconnect, PRINT_HIGH,
	CVAR_CHANGED, MAX_SERVERINFO_STRING
};

unsigned char *SvMainHw_Clients (void)	{ return (unsigned char *) svs.clients; }
double SvMainHw_Realtime (void)		{ return realtime; }
double SvMainHw_SvTime (void)		{ return sv.time; }
int SvMainHw_DmMode (void)		{ return dmMode.integer; }
int SvMainHw_ProgsHaveSiege (void)	{ return SV_PROGS_HAVE_SIEGE ? 1 : 0; }
float SvMainHw_Timelimit (void)		{ return timelimit.value; }
float SvMainHw_Fraglimit (void)		{ return fraglimit.value; }
float SvMainHw_DefLosses (void)		{ return *sv_globals.defLosses; }
float SvMainHw_AttLosses (void)		{ return *sv_globals.attLosses; }
unsigned char *SvMainHw_NetFrom (void)	{ return (unsigned char *) &net_from; }
sizebuf_t *SvMainHw_NetMessage (void)	{ return &net_message; }
unsigned char *SvMainHw_Svs (void)	{ return (unsigned char *) &svs; }
FILE *SvMainHw_FragLogFile (void)	{ return sv_fraglogfile; }
unsigned char *SvMainHw_SvEdicts (void)	{ return (unsigned char *) sv.edicts; }
sizebuf_t *SvMainHw_ReliableDatagram (void)	{ return &sv.reliable_datagram; }
int *SvMainHw_GlobalSelf (void)		{ return sv_globals.self; }
int SvMainHw_ClientDisconnect (void)	{ return *sv_globals.ClientDisconnect; }
int SvMainHw_SpectatorDisconnect (void)	{ return SpectatorDisconnect; }
