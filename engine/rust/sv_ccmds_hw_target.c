/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layouts, globals and constants for sv_ccmds_hw.rs (#1171).
 * Nothing here is game logic: each value is a global's address, an
 * offsetof, a sizeof or a header constant.
 */
#include "quakedef.h"

/* sv_send.c's */
extern redirect_t sv_redirected;

_Static_assert (sizeof (client_state_t) == sizeof (int) && sizeof (redirect_t) == sizeof (int) &&
		sizeof (server_state_t) == sizeof (int), "client, server and redirect states are ints");
_Static_assert (sizeof (qboolean) == sizeof (int) && sizeof (func_t) == sizeof (int), "qboolean and func_t are ints");
_Static_assert (sizeof (netadr_t) == 8 && offsetof (netadr_t, port) == 4, "netadr_t: ip[4], port, pad");
_Static_assert (MAX_CLIENTS == 32, "HW client slots");
_Static_assert (RD_NONE == 0, "HW console redirect");
_Static_assert (PRINT_HIGH == 2 && PRINT_CHAT == 3, "Rust HW print levels");
_Static_assert (MAX_MASTERS == 8, "Rust HW master address count");
_Static_assert (MAX_LOCALINFO_STRING == 32768, "Rust HW localinfo limit");
_Static_assert (sizeof (((server_static_t *) 0)->stats.latched_active) == sizeof (double) &&
		sizeof (((server_static_t *) 0)->stats.latched_packets) == sizeof (int) &&
		sizeof (((server_static_t *) 0)->last_heartbeat) == sizeof (double), "stats and heartbeat widths");
_Static_assert (sizeof (((client_t *) 0)->netchan.frame_rate) == sizeof (float) &&
		sizeof (((client_t *) 0)->netchan.drop_count) == sizeof (int) &&
		sizeof (((client_t *) 0)->netchan.incoming_sequence) == sizeof (int), "netchan widths");
_Static_assert (sizeof (((client_t *) 0)->name) == 32, "sv_ccmds_hw.rs: client name size");
_Static_assert (MAX_QPATH <= 256 && MAX_OSPATH <= 4096, "sv_ccmds_hw.rs: path buffers");
_Static_assert (STATFRAMES == 100, "sv_ccmds_hw.rs: STATFRAMES");
_Static_assert (A2A_PING >= 0 && A2A_PING < 256 && PORT_MASTER < 65536, "ping byte, master port");

#define CL(field)	offsetof (client_t, field)
#define V(field)	offsetof (edict_t, v.field)
#define GLOBAL(field)	(void *) &sv_globals.field

/* sv_ccmds_hw.rs's TargetFacts, field for field. */
typedef struct {
	client_t	*clients;
	edict_t		**edicts;
	double		*last_heartbeat;
	const double	*latched_active, *latched_idle;
	const int	*latched_packets;
	const double	*time;
	const char	*name;
	const int	*state;
	const int	*redirected;
	char		*info;
	/* each &sv_globals.x: PR_LoadProgs repoints them per map */
	void		*g_time, *g_self, *g_smite_player, *g_def_losses, *g_att_losses;
	size_t		client_size, state_off, userid, cl_name, edict, spectator, playerclass;
	size_t		siege_team, userinfo, remote_address, frame_rate, drop_count;
	size_t		incoming_sequence, old_health, old_flags2;
	size_t		v_flags, v_movetype, v_items, v_health, v_frags, cvar_string;
	int		master_port, a2a_ping, max_qpath, max_ospath;
	int		max_serverinfo, fs_userdir;
	int		cs_zombie, cs_connected, cs_spawned, ss_active, dm_siege;
	int		it_shotgun;
	int		class_paladin, class_cleric, class_necromancer, class_theif, class_demon, class_dwarf;
	int		st_defender, st_attacker;
} sv_ccmds_hw_facts_t;

const sv_ccmds_hw_facts_t SvCcmdsHw_TargetFacts = {
	svs.clients, &sv.edicts, &svs.last_heartbeat,
	&svs.stats.latched_active, &svs.stats.latched_idle, &svs.stats.latched_packets,
	&sv.time, sv.name, (const int *) &sv.state,
	(const int *) &sv_redirected, svs.info,
	GLOBAL(time), GLOBAL(self), GLOBAL(SmitePlayer),
	GLOBAL(defLosses), GLOBAL(attLosses),
	sizeof (client_t), CL(state), CL(userid), CL(name), CL(edict), CL(spectator), CL(playerclass),
	CL(siege_team), CL(userinfo), CL(netchan.remote_address), CL(netchan.frame_rate),
	CL(netchan.drop_count), CL(netchan.incoming_sequence), CL(old_v.health), CL(old_v.flags2),
	V(flags), V(movetype), V(items), V(health), V(frags),
	offsetof (cvar_t, string),
	PORT_MASTER, A2A_PING, MAX_QPATH, MAX_OSPATH,
	MAX_SERVERINFO_STRING, FS_USERDIR,
	cs_zombie, cs_connected, cs_spawned, ss_active, DM_SIEGE,
	IT_SHOTGUN,
	CLASS_PALADIN, CLASS_CLERIC, CLASS_NECROMANCER, CLASS_THEIF, CLASS_DEMON, CLASS_DWARF,
	ST_DEFENDER, ST_ATTACKER
};
