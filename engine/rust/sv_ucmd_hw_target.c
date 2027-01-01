/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layouts, globals and constants for sv_ucmd_hw.rs (#1151).
 * Nothing here is game logic: each value is a global's address, an
 * offsetof, a sizeof or a header constant.
 */
#include "quakedef.h"

/* Shared Rust roll settings and sv_user.c's spectator and taunt settings. */
extern cvar_t cl_rollspeed, cl_rollangle, sv_spectalk, sv_allowtaunts;
/* sv_main.c's and sv_ccmds.c's */
extern cvar_t allow_download, allow_download_skins, allow_download_models;
extern cvar_t allow_download_sounds, allow_download_maps;
extern int fp_messages, fp_persecond, fp_secondsdead;
extern char fp_msg[];

_Static_assert (sizeof (client_state_t) == sizeof (int) && sizeof (redirect_t) == sizeof (int),
		"client state and redirect are ints");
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
_Static_assert (sizeof (((struct EffectT *) 0)->type) == sizeof (int), "effect type");
_Static_assert (sizeof (movevars_t) == 10 * sizeof (float), "ten movevars");
_Static_assert (sizeof (((server_t *) 0)->cd_track) == 1, "cd track byte");
_Static_assert (sizeof (((client_t *) 0)->name) == 32, "sv_ucmd_hw.rs: client name size");
_Static_assert (MAX_OSPATH <= 4096, "sv_ucmd_hw.rs: download name buffer");

#define CL(field)	offsetof (client_t, field)
#define V(field)	offsetof (edict_t, v.field)
#define GLOBAL(field)	(void *) &sv_globals.field

/* sv_ucmd_hw.rs's TargetFacts, field for field. */
typedef struct {
	client_t	*clients, **host_client;
	edict_t		**sv_player, **edicts;
	double		*realtime, *time;
	int		*spawncount;
	char		*info;
	const char	**model_precache, **sound_precache, **lightstyles;
	int		*num_signon, *signon_sizes;
	byte		*signon_buffers;
	size_t		signon_stride;
	char		*midi_name;
	byte		*cd_track;
	int		*num_edicts;
	byte		*effects;
	size_t		effect_size;
	const float	*movevars;
	dprograms_t	**progs;
	size_t		entityfields;
	/* each &sv_globals.x: PR_LoadProgs repoints them per map */
	void		*g_total_secrets, *g_total_monsters, *g_found_secrets, *g_killed_monsters;
	void		*g_time, *g_self, *g_parm, *g_client_connect, *g_put_client_in_server;
	void		*g_client_kill, *g_def_losses;
	func_t		*spectator_connect;
	cvar_t		*rollspeed, *rollangle, *spectalk, *allowtaunts;
	const int	*spectalk_integer, *allowtaunts_integer;
	const int	*dm_mode, *allow_download, *allow_skins, *allow_models, *allow_sounds, *allow_maps;
	const float	*maxspeed;
	const int	*fp_messages, *fp_persecond, *fp_secondsdead;
	const char	*fp_msg;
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
	int		cs_connected, cs_spawned, protocol_ext, max_sounds, max_models, max_datagram;
	int		max_clients, max_lightstyles, spawn_parms_count, max_effects, update_mask;
	int		max_ospath, max_info_string, dm_siege, dead_no;
	int		print_high, print_chat, print_sound, rd_client;
	/* svc_*, STAT_* and clc_*: the names are the header's macros */
	int		s_serverdata, s_cdtrack, s_midi_name, s_stufftext, s_soundlist;
	int		s_modellist, s_lightstyle, s_updatestatlong, s_download, s_updateping;
	int		stat_totalsecrets, stat_totalmonsters, stat_secrets, stat_monsters;
	int		c_nop, c_move, c_stringcmd, c_delta, c_tmove, c_inv_select, c_get_effect;
} sv_ucmd_hw_facts_t;

const sv_ucmd_hw_facts_t SvUcmdHw_TargetFacts = {
	svs.clients, &host_client, &sv_player, &sv.edicts, &realtime, &sv.time, &svs.spawncount,
	svs.info, sv.model_precache, sv.sound_precache, sv.lightstyles,
	&sv.num_signon_buffers, sv.signon_buffer_size, sv.signon_buffers[0], sizeof (sv.signon_buffers[0]),
	sv.midi_name, &sv.cd_track, &sv.num_edicts,
	(byte *) &sv.Effects[0].type, sizeof (sv.Effects[0]),
	&movevars.gravity, &progs, offsetof (dprograms_t, entityfields),
	GLOBAL(total_secrets), GLOBAL(total_monsters), GLOBAL(found_secrets), GLOBAL(killed_monsters),
	GLOBAL(time), GLOBAL(self), GLOBAL(parm), GLOBAL(ClientConnect), GLOBAL(PutClientInServer),
	GLOBAL(ClientKill), GLOBAL(defLosses),
	&SpectatorConnect,
	&cl_rollspeed, &cl_rollangle, &sv_spectalk, &sv_allowtaunts,
	&sv_spectalk.integer, &sv_allowtaunts.integer,
	&dmMode.integer, &allow_download.integer, &allow_download_skins.integer,
	&allow_download_models.integer, &allow_download_sounds.integer, &allow_download_maps.integer,
	&sv_maxspeed.value,
	&fp_messages, &fp_persecond, &fp_secondsdead, fp_msg, &file_from_pak,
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
	cs_connected, cs_spawned, PROTOCOL_VERSION_EXT, MAX_SOUNDS, MAX_MODELS, MAX_DATAGRAM,
	MAX_CLIENTS, MAX_LIGHTSTYLES, NUM_SPAWN_PARMS, MAX_EFFECTS, UPDATE_MASK,
	MAX_OSPATH, MAX_INFO_STRING, DM_SIEGE, DEAD_NO,
	PRINT_HIGH, PRINT_CHAT, PRINT_SOUND, RD_CLIENT,
	svc_serverdata, svc_cdtrack, svc_midi_name, svc_stufftext, svc_soundlist,
	svc_modellist, svc_lightstyle, svc_updatestatlong, svc_download, svc_updateping,
	STAT_TOTALSECRETS, STAT_TOTALMONSTERS, STAT_SECRETS, STAT_MONSTERS,
	clc_nop, clc_move, clc_stringcmd, clc_delta, clc_tmove, clc_inv_select, clc_get_effect
};

size_t SvUcmdHw_TargetFactsSize (void)
{
	return sizeof (SvUcmdHw_TargetFacts);
}
