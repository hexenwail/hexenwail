/* sv_main_hw_target.h -- the per-target facts engine/rust/src/sv_main_hw.rs
 * reads: HexenWorld's server main program, engine/hexenworld/server/
 * sv_main.c (#469 slice H).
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

#endif	/* SV_MAIN_HW_TARGET_H */
