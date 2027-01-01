/* sv_main_hw_target.c -- the facts engine/rust/src/sv_main_hw.rs needs from
 * hwsv's headers. The constant table holds fixed addresses, including
 * addresses of slots the engine rebinds when loading a map.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_main_hw_target.h"

_Static_assert (MAX_CLIENTS == 32 && MAX_PLAYER_CLASS == 6, "Rust HW client and class limits");
_Static_assert (sizeof (svs.clients[0].name) == 32, "Rust HW player name storage");
_Static_assert (FS_USERDIR == 3 && CVAR_CHANGED == (1U << 4), "Rust HW path and cvar selectors");
_Static_assert (STATFRAMES == 100, "HW frame statistics interval");
_Static_assert (sizeof (svs.clients[0].whensaid) == 10 * sizeof (double), "HW flood history");
_Static_assert (UPDATE_BACKUP == 64, "Rust HW client frame history");
_Static_assert (RD_PACKET == 2 && A2C_PRINT == 'n' && src_command == 1, "HW console replies");
_Static_assert (OLD_PROTOCOL_VERSION == 24 && PROTOCOL_VERSION == 25 && PROTOCOL_VERSION_EXT == 26 &&
	PROTOCOL_VERSION_HEXENWAIL_1 == 100, "HW wire versions");
_Static_assert (A2S_ECHO == 'g' && S2C_CONNECTION == 'j' && A2A_PING == 'k' &&
	A2A_ACK == 'l' && A2A_NACK == 'm', "HW connectionless opcodes");
_Static_assert (S2M_HEARTBEAT == 'a' && S2M_SHUTDOWN == 'C' && PORT_MASTER == 26900 &&
	PORT_SERVER == 26950, "HW master protocol");
_Static_assert (_PRINT_NORMAL == 0 && _PRINT_TERMONLY == 1 && _PRINT_DEVEL == 2, "Rust console print flags");
_Static_assert (PRINT_HIGH == 2, "Rust HW high print level");
_Static_assert (MAX_MASTERS == 8, "Rust HW master address count");
_Static_assert (MAX_MODELS == 512 && MAX_SOUNDS == 256, "Rust HW precache limits");
_Static_assert (MAX_DATAGRAM == 1400, "Rust HW datagram limit");
_Static_assert (MAX_INFO_STRING == 196 && MAX_SERVERINFO_STRING == 512, "Rust HW info limits");
_Static_assert (sizeof (svs.clients[0].userinfo) == MAX_INFO_STRING &&
	sizeof (svs.info) == MAX_SERVERINFO_STRING, "Rust HW info storage");
_Static_assert (sizeof (netadr_t) == 8 && offsetof (netadr_t, ip) == 0 && offsetof (netadr_t, port) == 4, "Rust NetAdrC");
_Static_assert (sizeof (server_state_t) == sizeof (int), "Rust HW server state");
_Static_assert (svc_disconnect == 2 && svc_time == 7 && svc_print == 8, "shared server opcodes");
_Static_assert (svc_updateping == 36 && svc_updateentertime == 37 && svc_updateuserinfo == 40, "HW client opcodes");
_Static_assert (svc_updatedminfo == 75 && svc_updatesiegeinfo == 76 &&
                svc_updatesiegeteam == 77 && svc_updatesiegelosses == 78, "HW scoreboard opcodes");

#define C(member)	offsetof (client_t, member)
#define V(member)	offsetof (entvars_t, member)

const sv_main_hw_facts_t SvMainHw_TargetFacts =
{
	(unsigned char *) svs.clients, (unsigned char *) &svs, &sv.time, &sv.state,
	&sv.edicts, &sv.reliable_datagram, &sv_globals.self,
	&sv_globals.ClientDisconnect, &SpectatorDisconnect, &sv_globals.SetNewParms,
	&sv_globals.parm, "Exe: " __TIME__ " " __DATE__ "\n",
	C(state), C(portals), C(userid), C(userinfo),
	C(edict), C(name), C(playerclass), C(siege_team),
	C(next_playerclass), C(messagelevel),
	C(connection_started), C(old_frags), C(frames),
	C(netchan.rate), sizeof (client_t),
	sizeof (client_frame_t), offsetof (client_frame_t, ping_time),
	offsetof (edict_t, v), V(level), V(health), V(next_playerclass),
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
	C(spawn_parms),
	C(send_message), offsetof (server_static_t, stats),
	offsetof (svstats_t, active), offsetof (svstats_t, idle),
	offsetof (svstats_t, count), offsetof (svstats_t, packets),
	offsetof (svstats_t, latched_active), offsetof (svstats_t, latched_idle),
	offsetof (svstats_t, latched_packets),
	offsetof (server_static_t, last_heartbeat),
	offsetof (server_static_t, heartbeat_sequence),
	&sv_globals.defLosses, &sv_globals.attLosses,
	ENGINE_VERSION
};

