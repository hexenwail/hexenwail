/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layouts, globals and constants for sv_ucmd_hw.rs (#1151).
 * Nothing here is game logic: each value is a global's address, an
 * offsetof, a sizeof or a header constant.
 */
#include "quakedef.h"

_Static_assert (sizeof (client_state_t) == sizeof (int) && sizeof (redirect_t) == sizeof (int),
		"client state and redirect are ints");
_Static_assert (RD_CLIENT == 1, "HW client redirect");
_Static_assert (MAX_CLIENTS == 32 && UPDATE_BACKUP == 64 && UPDATE_MASK == 63,
                "HW client slots and frame ring");
_Static_assert (sizeof (qboolean) == sizeof (int) && sizeof (string_t) == sizeof (int) &&
		sizeof (func_t) == sizeof (int), "qboolean, string_t and func_t are ints");
_Static_assert (sizeof (((client_t *) 0)->whensaid[0]) == sizeof (double) &&
		sizeof (((client_t *) 0)->lockedtill) == sizeof (double) &&
		sizeof (((client_t *) 0)->netchan.rate) == sizeof (double) &&
		sizeof (((client_t *) 0)->frames[0].senttime) == sizeof (double) &&
		sizeof (((client_t *) 0)->frames[0].ping_time) == sizeof (float) &&
		sizeof (((client_t *) 0)->netchan.frame_latency) == sizeof (float),
		"client clock and rate widths");
_Static_assert (sizeof (((client_t *) 0)->whensaid) == 10 * sizeof (double), "flood history");
_Static_assert (sizeof (((dprograms_t *) 0)->entityfields) == sizeof (int), "entityfields");
_Static_assert (sizeof (((server_t *) 0)->cd_track) == 1, "cd track byte");
_Static_assert (sizeof (((client_t *) 0)->name) == 32, "sv_ucmd_hw.rs: client name size");
_Static_assert (sizeof (((client_t *) 0)->userinfo) == MAX_INFO_STRING, "HW client info capacity");
_Static_assert (sizeof (sv.model_precache) == MAX_MODELS * sizeof (sv.model_precache[0]) &&
		sizeof (sv.sound_precache) == MAX_SOUNDS * sizeof (sv.sound_precache[0]), "HW precache capacities");
_Static_assert (MAX_LIGHTSTYLES == 64 &&
		sizeof (sv.lightstyles) == MAX_LIGHTSTYLES * sizeof (sv.lightstyles[0]),
		"HW signon lightstyle capacity");
_Static_assert (MAX_OSPATH <= 4096, "sv_ucmd_hw.rs: download name buffer");
_Static_assert (PRINT_HIGH == 2 && PRINT_CHAT == 3 && PRINT_SOUND == 4, "Rust HW print levels");
_Static_assert (DEAD_NO == 0, "player_commands.rs: live player deadflag");
_Static_assert (svc_serverdata == 11 && svc_cdtrack == 32 && svc_midi_name == 65 &&
                svc_stufftext == 9 && svc_soundlist == 46 && svc_modellist == 45 &&
                svc_download == 41 && svc_updateping == 36, "HW signon and command opcodes");
_Static_assert (svc_lightstyle == 12 && STAT_TOTALSECRETS == 11 && STAT_TOTALMONSTERS == 12 &&
		STAT_SECRETS == 13 && STAT_MONSTERS == 14, "sv_signon.rs: shared wire constants");

#define CL(field)	offsetof (client_t, field)
#define V(field)	offsetof (edict_t, v.field)
#define GLOBAL(field)	(void *) &sv_globals.field

/* sv_ucmd_hw.rs's TargetFacts, field for field. */
typedef struct {
	client_t	*clients;
	edict_t		**edicts;
	double		*time;
	int		*spawncount;
	char		*info;
	const char	**model_precache, **sound_precache, **lightstyles;
	int		*num_signon, *signon_sizes;
	byte		*signon_buffers;
	size_t		signon_stride;
	char		*midi_name;
	byte		*cd_track;
	int		*num_edicts;
	dprograms_t	**progs;
	size_t		entityfields;
	/* each &sv_globals.x: PR_LoadProgs repoints them per map */
	void		*g_total_secrets, *g_total_monsters, *g_found_secrets, *g_killed_monsters;
	void		*g_time, *g_self, *g_parm, *g_client_connect, *g_put_client_in_server;
	void		*g_client_kill, *g_def_losses;
	func_t		*spectator_connect;
	const int	*file_from_pak;
	size_t		client_size;
	size_t		state_off, protocol, spectator, sendinfo, portals, userinfo, localtime;
	size_t		cl_maxspeed, entgravity, edict, name, siege_team, next_playerclass;
	size_t		messagelevel, connection_started, send_message, spawn_parms, stats, stats_size;
	size_t		frames, frame_size, senttime, ping_time, download, downloadsize, downloadcount;
	size_t		spec_track, whensaid, whensaidhead, lockedtill, delta_sequence, message;
	size_t		frame_latency, frame_rate, drop_count, good_count, rate;
	size_t		incoming_sequence, incoming_acknowledged, outgoing_sequence, send_all_v;
	size_t		v_entvars, v_colormap, v_team, v_siege_team, v_netname, v_next_playerclass;
	size_t		v_has_portals, v_origin, v_view_ofs, v_classname, v_health, v_deadflag;
	size_t		v_skin, v_inventory;
	int		max_ospath;
} sv_ucmd_hw_facts_t;

const sv_ucmd_hw_facts_t SvUcmdHw_TargetFacts = {
	svs.clients, &sv.edicts, &sv.time, &svs.spawncount,
	svs.info, sv.model_precache, sv.sound_precache, sv.lightstyles,
	&sv.num_signon_buffers, sv.signon_buffer_size, sv.signon_buffers[0], sizeof (sv.signon_buffers[0]),
	sv.midi_name, &sv.cd_track, &sv.num_edicts,
	&progs, offsetof (dprograms_t, entityfields),
	GLOBAL(total_secrets), GLOBAL(total_monsters), GLOBAL(found_secrets), GLOBAL(killed_monsters),
	GLOBAL(time), GLOBAL(self), GLOBAL(parm), GLOBAL(ClientConnect), GLOBAL(PutClientInServer),
	GLOBAL(ClientKill), GLOBAL(defLosses),
	&SpectatorConnect,
	&file_from_pak,
	sizeof (client_t),
	CL(state), CL(protocol), CL(spectator), CL(sendinfo), CL(portals), CL(userinfo), CL(localtime),
	CL(maxspeed), CL(entgravity), CL(edict), CL(name), CL(siege_team), CL(next_playerclass),
	CL(messagelevel), CL(connection_started), CL(send_message), CL(spawn_parms), CL(stats),
	sizeof (((client_t *) 0)->stats),
	CL(frames), sizeof (client_frame_t), offsetof (client_frame_t, senttime),
	offsetof (client_frame_t, ping_time), CL(download), CL(downloadsize), CL(downloadcount),
	CL(spec_track), CL(whensaid), CL(whensaidhead), CL(lockedtill), CL(delta_sequence),
	CL(netchan.message),
	CL(netchan.frame_latency), CL(netchan.frame_rate), CL(netchan.drop_count),
	CL(netchan.good_count), CL(netchan.rate),
	CL(netchan.incoming_sequence), CL(netchan.incoming_acknowledged),
	CL(netchan.outgoing_sequence), CL(send_all_v),
	offsetof (edict_t, v), V(colormap), V(team), V(siege_team), V(netname), V(next_playerclass),
	V(has_portals), V(origin), V(view_ofs), V(classname), V(health), V(deadflag),
	V(skin), V(inventory),
	MAX_OSPATH
};
