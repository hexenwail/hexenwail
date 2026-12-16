/* sv_main_hw_target.h -- the per-target facts engine/rust/src/sv_main_hw.rs
 * reads: HexenWorld's server main program, engine/hexenworld/server/
 * sv_main.c (#469 slices H and I).
 *
 * hwsv alone compiles this, through engine/rust/sv_main_hw_target.c, with
 * HexenWorld's headers: client_t is hexenworld/server/server.h's, entvars_t
 * hexenworld/shared/progdefs.h's, the svc_* numbers and A2C_PRINT
 * hexenworld/shared/protocol.h's and netadr_t hexenworld/shared/net.h's.
 *
 * Field order is the contract with sv_main_hw.rs's SvMainHwFacts, and
 * engine/rust/tests/abi_layout.c checks it either side of the size_t/int
 * seam.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_MAIN_HW_TARGET_H
#define SV_MAIN_HW_TARGET_H

#include <stddef.h>
#include <stdio.h>	/* FILE, for SvMainHw_FragLogFile */

typedef struct sv_main_hw_facts_s
{
	/* H1: client_t members, the width of name and userinfo, and sizeof
	 * (client_t), the stride of svs.clients */
	size_t	client_state, client_portals, client_userid, client_userinfo;
	size_t	client_edict, client_name, client_playerclass, client_siege_team;
	size_t	client_next_playerclass, client_messagelevel;
	size_t	client_connection_started, client_old_frags, client_frames;
	size_t	client_netchan_rate, client_size, name_size, userinfo_size;
	/* H1: sizeof (client_frame_t) and its ping_time */
	size_t	frame_size, frame_ping_time;
	/* H1: edict_t's v; the entvars_t members, relative to v */
	size_t	edict_v, v_level, v_health, v_next_playerclass;
	/* H2: netadr_t's ip, the four bytes SV_FilterPacket reads */
	size_t	netadr_ip;
	/* H3: client_t's spectator; server_static_t's info, logsequence,
	 * logtime, log and log_buf, sizeof (sizebuf_t), the stride of log, and
	 * sizeof (svs.log_buf[0]), the stride of log_buf */
	size_t	client_spectator;
	size_t	svs_info, svs_logsequence, svs_logtime, svs_log, svs_log_buf;
	size_t	sizebuf_size, log_buf_size;
	/* H4a: client_t's netchan.message, netchan.last_received and download;
	 * entvars_t's frags and puzzle_inv1, relative to v */
	size_t	client_netchan_message, client_netchan_last_received;
	size_t	client_download, v_frags, v_puzzle_inv1;
	/* H4b: client_t's netchan, netchan.remote_address, protocol, datagram,
	 * datagram_buf (and its size), whensaid, whensaidhead, lockedtill and
	 * spawn_parms; sizeof (netadr_t), the address SVC_DirectConnect copies */
	size_t	client_netchan, client_netchan_remote_address, client_protocol;
	size_t	client_datagram, client_datagram_buf, datagram_buf_size;
	size_t	client_whensaid, client_whensaidhead, client_lockedtill;
	size_t	client_spawn_parms, netadr_size;
	/* H4c: client_t's send_message; server_static_t's stats, and svstats_t's
	 * active, idle, count, packets, latched_active, latched_idle and
	 * latched_packets, relative to it */
	size_t	client_send_message, svs_stats;
	size_t	stats_active, stats_idle, stats_count, stats_packets;
	size_t	stats_latched_active, stats_latched_idle, stats_latched_packets;
	/* I1: server_static_t's last_heartbeat and heartbeat_sequence;
	 * netadr_t's port */
	size_t	svs_last_heartbeat, svs_heartbeat_sequence, netadr_port;
	/* H1: cs_spawned, MAX_CLIENTS, UPDATE_BACKUP, MAX_INFO_STRING, DM_SIEGE,
	 * CLASS_PALADIN, CLASS_DEMON, MAX_PLAYER_CLASS and the svc numbers
	 * SV_FullClientUpdate writes (protocol.h macros, so the members cannot
	 * take their names) */
	int	cs_spawned, max_clients, update_backup, max_info_string;
	int	dm_siege, class_paladin, class_demon, max_player_class;
	int	msg_updatedminfo, msg_updatesiegeinfo, msg_updatesiegeteam;
	int	msg_updatesiegelosses, msg_time, msg_updateping;
	int	msg_updateentertime, msg_updateuserinfo;
	/* H2: Con_Printf's flags (_PRINT_NORMAL), FS_USERDIR for writeip's
	 * FS_MakePath, and A2C_PRINT, the fifth byte of SV_SendBan's packet */
	int	print_normal, fs_userdir, a2c_print;
	/* H3: cs_connected; Con_DPrintf's flags (_PRINT_DEVEL); RD_PACKET, the
	 * redirect the replies go through; src_command, the source rcon's
	 * command runs as; the one-character requests and replies A2A_PING,
	 * A2A_ACK, A2A_NACK and A2S_ECHO, as the C's char literals read; and
	 * MAX_DATAGRAM, which sizes SVC_Log's buffer */
	int	cs_connected, print_devel, rd_packet, src_command;
	int	a2a_ping, a2a_ack, a2a_nack, a2s_echo, max_datagram;
	/* H4a: cs_free and cs_zombie; svc_disconnect, the byte SV_DropClient
	 * writes; PRINT_HIGH, the timeout broadcast's level; CVAR_CHANGED, the
	 * flag SV_CheckVars tests and clears; and MAX_SERVERINFO_STRING, the
	 * size of svs.info */
	int	cs_free, cs_zombie, msg_disconnect, print_high;
	int	cvar_changed, max_serverinfo_string;
	/* H4b: S2C_CONNECTION, the byte a new client is accepted with; the
	 * three protocols a client can get (PROTOCOL_VERSION,
	 * PROTOCOL_VERSION_EXT and PROTOCOL_VERSION_HEXENWAIL_1);
	 * NUM_SPAWN_PARMS; and the length of client_t's whensaid */
	int	s2c_connection, protocol_version, protocol_version_ext;
	int	protocol_version_hexenwail_1, num_spawn_parms, whensaid_count;
	/* H4c: STATFRAMES, the frames SV_Frame's timing statistics latch over */
	int	statframes;
	/* I1: svc_print, the byte SV_FinalMessage starts with; MAX_MASTERS,
	 * the length of master_adr; S2M_HEARTBEAT and S2M_SHUTDOWN, the bytes
	 * the masters are told with; and PORT_SERVER, the port SV_InitNet
	 * opens without -port */
	int	msg_print, max_masters, s2m_heartbeat, s2m_shutdown, port_server;
} sv_main_hw_facts_t;

extern const sv_main_hw_facts_t	SvMainHw_TargetFacts;

/* H1: what SV_FullClientUpdate and SV_ExtractFromUserinfo read from the
 * server's own globals, at call time: svs.clients, realtime, sv.time,
 * dmMode.integer, SV_PROGS_HAVE_SIEGE (whether sv_globals.defLosses is set)
 * as 0 or 1, timelimit.value, fraglimit.value, and the two siege loss
 * counts the progs keep, *sv_globals.defLosses and *sv_globals.attLosses
 * (read only when SV_PROGS_HAVE_SIEGE). */
unsigned char	*SvMainHw_Clients (void);
double		SvMainHw_Realtime (void);
double		SvMainHw_SvTime (void);
int		SvMainHw_DmMode (void);
int		SvMainHw_ProgsHaveSiege (void);
float		SvMainHw_Timelimit (void);
float		SvMainHw_Fraglimit (void);
float		SvMainHw_DefLosses (void);
float		SvMainHw_AttLosses (void);

/* H2: &net_from, the sender of the packet being read, which SV_FilterPacket
 * reads and SV_SendBan sends to. */
unsigned char	*SvMainHw_NetFrom (void);

/* H3: &net_message, the packet being read, whose data SVC_RemoteCommand
 * prints and an A2S_ECHO sends back; &svs, read through the facts' svs_*
 * offsets; and sv_fraglogfile, which SVC_Log only tests against NULL. */
sizebuf_t	*SvMainHw_NetMessage (void);
unsigned char	*SvMainHw_Svs (void);
FILE		*SvMainHw_FragLogFile (void);

/* H4a: sv.edicts, which EDICT_TO_PROG subtracts; &sv.reliable_datagram,
 * where SV_DropClient's scoreboard update goes; sv_globals.self, the int
 * the progs read as self; and the two functions SV_DropClient runs, read at
 * call time: *sv_globals.ClientDisconnect and pr_edict.c's
 * SpectatorDisconnect (0 when the progs have none). */
unsigned char	*SvMainHw_SvEdicts (void);
sizebuf_t	*SvMainHw_ReliableDatagram (void);
int		*SvMainHw_GlobalSelf (void);
int		SvMainHw_ClientDisconnect (void);
int		SvMainHw_SpectatorDisconnect (void);

/* H4b: what SVC_DirectConnect reads, at call time: sv_main.c's sv_protocol
 * (0 unless -protocol set it), sv_highchars.integer, the maxclients and
 * maxspectators cvars (whose addresses it hands Cvar_SetValueQuick),
 * *sv_globals.SetNewParms, and sv_globals.parm, the progs' spawn parms. */
int		SvMainHw_Protocol (void);
int		SvMainHw_HighChars (void);
cvar_t		*SvMainHw_MaxClients (void);
cvar_t		*SvMainHw_MaxSpectators (void);
int		SvMainHw_SetNewParms (void);
float		*SvMainHw_Parms (void);

/* H4c: &realtime and &sv.time, which SV_Frame advances. */
double		*SvMainHw_RealtimeAddr (void);
double		*SvMainHw_SvTimeAddr (void);

/* I1: master_adr, the masters Master_Heartbeat and Master_Shutdown send to
 * (sv_ccmds.c's setmaster fills it); &sv_logfile, which SV_Shutdown closes
 * and clears (it reads sv_fraglogfile through SvMainHw_FragLogFile); and
 * com_argc and com_argv, the command line SV_InitNet reads -port from. */
unsigned char	*SvMainHw_MasterAdr (void);
FILE		**SvMainHw_LogFileAddr (void);
int		SvMainHw_Argc (void);
char		**SvMainHw_Argv (void);

/* I2: what SV_Init and SV_InitLocal read besides the table above, in a table
 * of their own: sizeof (localmodels[0]), the stride of localmodels;
 * ENGINE_VERSION, the "*version" star key's value, as the double va's
 * "%4.2f" is passed; MAX_MODELS, ss_dead and Sys_Printf's flags
 * (_PRINT_TERMONLY); and every cvar SV_InitLocal registers or hands a
 * callback, each once, in the order it first names them.  The cvars stay C
 * objects where they are defined (sv_main.c, sys_unix.c or sys_win.c,
 * sv_phys.c, h2shared/pr_cmds.c, sv_move.c) or the Rust statics they are
 * (sv_main_hw.rs's timeout, zombietime, password, spectator_password,
 * rcon_password, filterban). */
typedef struct sv_main_hw_init_facts_s
{
	size_t		localmodel_size;
	double		engine_version;
	int		max_models, ss_dead, print_termonly;
	struct cvar_s	*developer, *sys_nostdout, *rcon_password, *password;
	struct cvar_s	*spectator_password, *sv_mintic, *sv_maxtic;
	struct cvar_s	*deathmatch, *coop, *fraglimit, *timelimit, *teamplay;
	struct cvar_s	*samelevel, *maxclients, *maxspectators, *randomclass;
	struct cvar_s	*damagescale, *shyrespawn, *spartanprint, *meleedamscale;
	struct cvar_s	*manascale, *tomemode, *tomerespawn, *w2respawn;
	struct cvar_s	*altrespawn, *fixedlevel, *autoitems, *dmmode, *easyfourth;
	struct cvar_s	*patternrunner, *spawn, *hostname, *noexit, *sv_maxspeed;
	struct cvar_s	*skill, *timeout, *zombietime, *sv_maxvelocity, *sv_gravity;
	struct cvar_s	*sv_stopspeed, *sv_spectatormaxspeed, *sv_accelerate;
	struct cvar_s	*sv_airaccelerate, *sv_wateraccelerate, *sv_friction;
	struct cvar_s	*sv_waterfriction, *sv_aim, *sv_debugmovestep, *filterban;
	struct cvar_s	*allow_download, *allow_download_skins;
	struct cvar_s	*allow_download_models, *allow_download_sounds;
	struct cvar_s	*allow_download_maps, *sv_highchars, *sv_phs;
	struct cvar_s	*sv_namedistance, *sv_ce_scale, *sv_ce_max_size;
} sv_main_hw_init_facts_t;

extern const sv_main_hw_init_facts_t	SvMainHw_InitFacts;

/* I2: the server globals SV_Init and SV_InitLocal read and write, at call
 * time: localmodels; &sv_protocol, which -protocol sets;
 * host_parms->membase and host_parms->memsize; &host_hunklevel and
 * &host_initialized; sv.state; and "Exe: " __TIME__ " " __DATE__ "\n", the
 * line SV_Init prints as its own format, compiled here: it is this file's
 * build stamp, where the C's was sv_main.c's. */
char		*SvMainHw_LocalModels (void);
int		*SvMainHw_ProtocolAddr (void);
void		*SvMainHw_MemBase (void);
int		SvMainHw_MemSize (void);
int		*SvMainHw_HostHunkLevel (void);
int		*SvMainHw_HostInitialized (void);
int		SvMainHw_SvState (void);
const char	*SvMainHw_ExeStamp (void);

#endif	/* SV_MAIN_HW_TARGET_H */
