/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layouts, globals and constants for sv_ccmds_hw.rs (#1171).
 * Nothing here is game logic: each value is a global's address, an
 * offsetof, a sizeof or a header constant.
 */
#include "quakedef.h"

/* sv_ccmds.c's, non-static for this table since #1171 */
extern qboolean sv_allow_cheats;
extern int fp_messages, fp_persecond, fp_secondsdead;
extern char fp_msg[255];
/* sv_send.c's */
extern redirect_t sv_redirected;

_Static_assert (sizeof (client_state_t) == sizeof (int) && sizeof (redirect_t) == sizeof (int) &&
		sizeof (server_state_t) == sizeof (int), "client, server and redirect states are ints");
_Static_assert (sizeof (qboolean) == sizeof (int) && sizeof (func_t) == sizeof (int), "qboolean and func_t are ints");
_Static_assert (sizeof (netadr_t) == 8 && offsetof (netadr_t, port) == 4, "netadr_t: ip[4], port, pad");
_Static_assert (sizeof (((server_static_t *) 0)->stats.latched_active) == sizeof (double) &&
		sizeof (((server_static_t *) 0)->stats.latched_packets) == sizeof (int) &&
		sizeof (((server_static_t *) 0)->last_heartbeat) == sizeof (double), "stats and heartbeat widths");
_Static_assert (sizeof (((client_t *) 0)->netchan.frame_rate) == sizeof (float) &&
		sizeof (((client_t *) 0)->netchan.drop_count) == sizeof (int) &&
		sizeof (((client_t *) 0)->netchan.incoming_sequence) == sizeof (int), "netchan widths");
_Static_assert (sizeof (((client_t *) 0)->name) == 32, "sv_ccmds_hw.rs: client name size");
_Static_assert (sizeof (fp_msg) == 255, "fp_msg is char[255]");
_Static_assert (sizeof (((cvar_t *) 0)->value) == sizeof (float), "cvar value is a float");
_Static_assert (MAX_QPATH <= 256 && MAX_OSPATH <= 4096, "sv_ccmds_hw.rs: path buffers");
_Static_assert (STATFRAMES == 100, "sv_ccmds_hw.rs: STATFRAMES");
_Static_assert (A2A_PING >= 0 && A2A_PING < 256 && PORT_MASTER < 65536, "ping byte, master port");

#define CL(field)	offsetof (client_t, field)
#define V(field)	offsetof (edict_t, v.field)
#define GLOBAL(field)	(void *) &sv_globals.field

/* sv_ccmds_hw.rs's TargetFacts, field for field. */
typedef struct {
	client_t	*clients, **host_client;
	edict_t		**sv_player, **edicts;
	netadr_t	*master_adr;
	double		*last_heartbeat;
	FILE		**logfile, **fraglogfile;
	qboolean	*allow_cheats;
	const double	*latched_active, *latched_idle;
	const int	*latched_packets;
	const netadr_t	*local_adr;
	const int	*dm_mode;
	const double	*time;
	const char	*name;
	const int	*state;
	const int	*redirected;
	char		*info, *localinfo;
	int		*fp_messages, *fp_persecond, *fp_secondsdead;
	char		*fp_msg;
	/* each &sv_globals.x: PR_LoadProgs repoints them per map */
	void		*g_time, *g_self, *g_client_kill, *g_smite_player, *g_def_losses, *g_att_losses;
	size_t		client_size, state_off, userid, cl_name, edict, spectator, playerclass;
	size_t		siege_team, userinfo, remote_address, frame_rate, drop_count;
	size_t		incoming_sequence, old_health, old_flags2;
	size_t		v_flags, v_movetype, v_items, v_health, v_frags, cvar_string, cvar_value;
	int		max_clients, max_masters, master_port, a2a_ping, max_qpath, max_ospath;
	int		max_serverinfo, max_localinfo, fs_userdir;
	int		cs_zombie, cs_connected, cs_spawned, ss_active, rd_none, dm_siege;
	int		print_high, print_chat, fl_godmode, movetype_noclip, movetype_walk, it_shotgun;
	int		class_paladin, class_cleric, class_necromancer, class_theif, class_demon, class_dwarf;
	int		st_defender, st_attacker;
} sv_ccmds_hw_facts_t;

const sv_ccmds_hw_facts_t SvCcmdsHw_TargetFacts = {
	svs.clients, &host_client, &sv_player, &sv.edicts, master_adr, &svs.last_heartbeat,
	&sv_logfile, &sv_fraglogfile, &sv_allow_cheats,
	&svs.stats.latched_active, &svs.stats.latched_idle, &svs.stats.latched_packets,
	&net_local_adr, &dmMode.integer, &sv.time, sv.name, (const int *) &sv.state,
	(const int *) &sv_redirected, svs.info, localinfo,
	&fp_messages, &fp_persecond, &fp_secondsdead, fp_msg,
	GLOBAL(time), GLOBAL(self), GLOBAL(ClientKill), GLOBAL(SmitePlayer),
	GLOBAL(defLosses), GLOBAL(attLosses),
	sizeof (client_t), CL(state), CL(userid), CL(name), CL(edict), CL(spectator), CL(playerclass),
	CL(siege_team), CL(userinfo), CL(netchan.remote_address), CL(netchan.frame_rate),
	CL(netchan.drop_count), CL(netchan.incoming_sequence), CL(old_v.health), CL(old_v.flags2),
	V(flags), V(movetype), V(items), V(health), V(frags),
	offsetof (cvar_t, string), offsetof (cvar_t, value),
	MAX_CLIENTS, MAX_MASTERS, PORT_MASTER, A2A_PING, MAX_QPATH, MAX_OSPATH,
	MAX_SERVERINFO_STRING, MAX_LOCALINFO_STRING, FS_USERDIR,
	cs_zombie, cs_connected, cs_spawned, ss_active, RD_NONE, DM_SIEGE,
	PRINT_HIGH, PRINT_CHAT, FL_GODMODE, MOVETYPE_NOCLIP, MOVETYPE_WALK, IT_SHOTGUN,
	CLASS_PALADIN, CLASS_CLERIC, CLASS_NECROMANCER, CLASS_THEIF, CLASS_DEMON, CLASS_DWARF,
	ST_DEFENDER, ST_ATTACKER
};

size_t SvCcmdsHw_TargetFactsSize (void)
{
	return sizeof (SvCcmdsHw_TargetFacts);
}
