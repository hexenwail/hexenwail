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
	C(netchan), C(netchan.remote_address), C(protocol),
	C(datagram), C(datagram_buf), sizeof (((client_t *) 0)->datagram_buf),
	C(whensaid), C(whensaidhead), C(lockedtill),
	C(spawn_parms), sizeof (netadr_t),
	C(send_message), offsetof (server_static_t, stats),
	offsetof (svstats_t, active), offsetof (svstats_t, idle),
	offsetof (svstats_t, count), offsetof (svstats_t, packets),
	offsetof (svstats_t, latched_active), offsetof (svstats_t, latched_idle),
	offsetof (svstats_t, latched_packets),
	offsetof (server_static_t, last_heartbeat),
	offsetof (server_static_t, heartbeat_sequence), offsetof (netadr_t, port),
	cs_spawned, MAX_CLIENTS, UPDATE_BACKUP, MAX_INFO_STRING,
	DM_SIEGE, CLASS_PALADIN, CLASS_DEMON, MAX_PLAYER_CLASS,
	svc_updatedminfo, svc_updatesiegeinfo, svc_updatesiegeteam,
	svc_updatesiegelosses, svc_time, svc_updateping,
	svc_updateentertime, svc_updateuserinfo,
	_PRINT_NORMAL, FS_USERDIR, A2C_PRINT,
	cs_connected, _PRINT_DEVEL, RD_PACKET, src_command,
	A2A_PING, A2A_ACK, A2A_NACK, A2S_ECHO, MAX_DATAGRAM,
	cs_free, cs_zombie, svc_disconnect, PRINT_HIGH,
	CVAR_CHANGED, MAX_SERVERINFO_STRING,
	S2C_CONNECTION, PROTOCOL_VERSION, PROTOCOL_VERSION_EXT,
	PROTOCOL_VERSION_HEXENWAIL_1, NUM_SPAWN_PARMS,
	sizeof (((client_t *) 0)->whensaid) / sizeof (((client_t *) 0)->whensaid[0]),
	STATFRAMES,
	svc_print, MAX_MASTERS, S2M_HEARTBEAT, S2M_SHUTDOWN, PORT_SERVER
};

/* sv_main.c's: sv_protocol was static there until slice H4b, and no
 * header declares either */
extern int	sv_protocol;
extern cvar_t	maxspectators;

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
int SvMainHw_Protocol (void)		{ return sv_protocol; }
int SvMainHw_HighChars (void)		{ return sv_highchars.integer; }
cvar_t *SvMainHw_MaxClients (void)	{ return &maxclients; }
cvar_t *SvMainHw_MaxSpectators (void)	{ return &maxspectators; }
int SvMainHw_SetNewParms (void)		{ return *sv_globals.SetNewParms; }
float *SvMainHw_Parms (void)		{ return sv_globals.parm; }
double *SvMainHw_RealtimeAddr (void)	{ return &realtime; }
double *SvMainHw_SvTimeAddr (void)	{ return &sv.time; }
unsigned char *SvMainHw_MasterAdr (void)	{ return (unsigned char *) master_adr; }
FILE **SvMainHw_LogFileAddr (void)	{ return &sv_logfile; }
int SvMainHw_Argc (void)		{ return com_argc; }
char **SvMainHw_Argv (void)		{ return com_argv; }

/* I2: the cvars SV_InitLocal registers that no header declares.
 * sv_main.c's own are declared in host.h, server.h and net.h, or here;
 * sv_phys.c's, pr_cmds.c's sv_aim and sv_move.c's sv_debugmovestep were
 * declared in sv_main.c for SV_InitLocal;
 * the six that are sv_main_hw.rs's statics are the Rust's. */
extern cvar_t	timeout, zombietime, password, spectator_password;
extern cvar_t	rcon_password, filterban;
extern cvar_t	coop, deathmatch, fraglimit, timelimit, teamplay, samelevel;
extern cvar_t	randomclass, damageScale, shyRespawn, spartanPrint;
extern cvar_t	meleeDamScale, manaScale, tomeMode, tomeRespawn, w2Respawn;
extern cvar_t	altRespawn, fixedLevel, autoItems, easyFourth, patternRunner;
extern cvar_t	spawn;
extern cvar_t	sv_maxvelocity, sv_gravity, sv_aim, sv_stopspeed;
extern cvar_t	sv_spectatormaxspeed, sv_accelerate, sv_airaccelerate;
extern cvar_t	sv_wateraccelerate, sv_friction, sv_waterfriction;
extern cvar_t	sv_debugmovestep;
extern cvar_t	allow_download, allow_download_skins, allow_download_models;
extern cvar_t	allow_download_sounds, allow_download_maps;
extern cvar_t	sv_phs, sv_namedistance, sv_ce_scale, sv_ce_max_size;
extern int	host_hunklevel;

const sv_main_hw_init_facts_t SvMainHw_InitFacts =
{
	sizeof (localmodels[0]),
	ENGINE_VERSION,
	MAX_MODELS, ss_dead, _PRINT_TERMONLY,
	&developer, &sys_nostdout, &rcon_password, &password,
	&spectator_password, &sv_mintic, &sv_maxtic,
	&deathmatch, &coop, &fraglimit, &timelimit, &teamplay,
	&samelevel, &maxclients, &maxspectators, &randomclass,
	&damageScale, &shyRespawn, &spartanPrint, &meleeDamScale,
	&manaScale, &tomeMode, &tomeRespawn, &w2Respawn,
	&altRespawn, &fixedLevel, &autoItems, &dmMode, &easyFourth,
	&patternRunner, &spawn, &hostname, &noexit, &sv_maxspeed,
	&skill, &timeout, &zombietime, &sv_maxvelocity, &sv_gravity,
	&sv_stopspeed, &sv_spectatormaxspeed, &sv_accelerate,
	&sv_airaccelerate, &sv_wateraccelerate, &sv_friction,
	&sv_waterfriction, &sv_aim, &sv_debugmovestep, &filterban,
	&allow_download, &allow_download_skins,
	&allow_download_models, &allow_download_sounds,
	&allow_download_maps, &sv_highchars, &sv_phs,
	&sv_namedistance, &sv_ce_scale, &sv_ce_max_size
};

char *SvMainHw_LocalModels (void)	{ return localmodels[0]; }
int *SvMainHw_ProtocolAddr (void)	{ return &sv_protocol; }
void *SvMainHw_MemBase (void)		{ return host_parms->membase; }
int SvMainHw_MemSize (void)		{ return host_parms->memsize; }
int *SvMainHw_HostHunkLevel (void)	{ return &host_hunklevel; }
/* qboolean is a 4-byte enum, which GCC gives unsigned int: written as an
 * int, true (1) is the same bytes */
int *SvMainHw_HostInitialized (void)	{ return (int *) &host_initialized; }
int SvMainHw_SvState (void)		{ return sv.state; }
/* the C printed sv_main.c's own stamp; this is this file's */
const char *SvMainHw_ExeStamp (void)	{ return "Exe: " __TIME__ " " __DATE__ "\n"; }
