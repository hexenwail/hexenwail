/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only storage, layouts and constants for sv_spawn_hw.rs.
 * Nothing here is game logic: each value is a global's address, an
 * offsetof, a sizeof or a header constant.
 */
#include "quakedef.h"

_Static_assert (sizeof (client_state_t) == sizeof (int) && sizeof (server_state_t) == sizeof (int),
		"client and server states are ints");
_Static_assert (sizeof (qboolean) == sizeof (int) && sizeof (string_t) == sizeof (int) &&
		sizeof (func_t) == sizeof (int), "qboolean, string_t and func_t are ints");
_Static_assert (sizeof (((entity_state_t *) 0)->frame) == sizeof (int) &&
		sizeof (((entity_state_t *) 0)->scale) == sizeof (int), "baseline fields are ints");

/* SV_SpawnServer's `static char dummy[8]`: one zeroed object, the same
 * address for every map, as the C function-local static was. */
static char SvSpawnHw_Dummy[8];

#define BUFFER(field)	{ &sv.field, sv.field##_buf, sizeof (sv.field##_buf) }
#define BASE(field)	offsetof (edict_t, baseline.field)
#define ENT(field)	offsetof (edict_t, v.field)
#define GLOBAL(field)	(void *) &sv_globals.field

typedef struct {
	sizebuf_t	*buf;
	byte		*data;
	int		size;
} spawn_buffer_t;

/* sv_spawn_hw.rs's TargetFacts, field for field. */
typedef struct {
	byte		*sv;
	size_t		sv_size;
	server_state_t	*state;
	double		*time;
	int		*current_skill, *num_edicts;
	edict_t		**edicts;
	qmodel_t	**world, **models;
	const char	**models_precache, **sounds_precache;
	byte		**pvs, **phs;
	char		*dummy, *localmodels;
	size_t		localmodel_size;
	char		*name, *startspot, *modelname, *info;
	size_t		name_size, startspot_size, modelname_size, info_size;
	spawn_buffer_t	datagram, reliable, multicast, master, signon;
	int		*num_signon, *signon_sizes;
	byte		*signon_buffers;
	size_t		signon_stride;
	int		*spawncount, *serverflags;
	qboolean	*changelevel_issued;
	byte		*clients;
	client_t	**host_client;
	size_t		client_size, client_state, client_edict, client_old_frags, client_spawn_parms;
	const int	*edict_size, *hunklevel, *string_count;
	double		*frametime, *realtime;
	size_t		model_name, model_submodels, model_entities, model_numleafs, model_leafs, leaf_size;
	size_t		e_free, es_origin, es_angles, es_modelindex, es_frame, es_colormap, es_skin;
	size_t		es_scale, es_drawflags, es_abslight;
	size_t		v_origin, v_angles, v_frame, v_skin, v_model, v_modelindex, v_scale;
	size_t		v_drawflags, v_abslight, v_solid, v_movetype, v_message, v_netname;
	/* each &sv_globals.x: PR_LoadProgs repoints them per map */
	void		*g_self, *g_change_parms, *g_parm, *g_serverflags, *g_startspot, *g_mapname;
	void		*g_coop, *g_deathmatch, *g_randomclass, *g_damage_scale, *g_shy_respawn;
	void		*g_spartan_print, *g_melee_scale, *g_mana_scale, *g_tome_mode, *g_tome_respawn;
	void		*g_w2_respawn, *g_alt_respawn, *g_fixed_level, *g_auto_items, *g_dm_mode;
	void		*g_easy_fourth, *g_pattern_runner, *g_max_players;
	const int	*coop_integer, *skill_integer, *temp_edicts;
	const float	*coop, *deathmatch, *randomclass, *damage_scale, *shy_respawn, *spartan_print;
	const float	*melee_scale, *mana_scale, *tome_mode, *tome_respawn, *w2_respawn, *alt_respawn;
	const float	*fixed_level, *auto_items, *dm_mode, *easy_fourth, *pattern_runner, *maxclients;
	int		max_models, max_signon, max_clients, spawn_parms, max_leafs, max_edicts;
	int		connected, spawned, dead, loading, active;
	int		solid_bsp, movetype_push, spawnbaseline, normal, developer;
	double		frame_time;
} sv_spawn_hw_facts_t;

const sv_spawn_hw_facts_t SvSpawnHw_TargetFacts = {
	(byte *) &sv, sizeof (sv), &sv.state, &sv.time, &sv.current_skill, &sv.num_edicts, &sv.edicts,
	&sv.worldmodel, sv.models, sv.model_precache, sv.sound_precache, &sv.pvs, &sv.phs,
	SvSpawnHw_Dummy, localmodels[0], sizeof (localmodels[0]),
	sv.name, sv.startspot, sv.modelname, svs.info,
	sizeof (sv.name), sizeof (sv.startspot), sizeof (sv.modelname), MAX_SERVERINFO_STRING,
	BUFFER(datagram), BUFFER(reliable_datagram), BUFFER(multicast), BUFFER(master),
	{ &sv.signon, sv.signon_buffers[0], sizeof (sv.signon_buffers[0]) },
	&sv.num_signon_buffers, sv.signon_buffer_size,
	sv.signon_buffers[0], sizeof (sv.signon_buffers[0]),
	&svs.spawncount, &svs.serverflags, &svs.changelevel_issued,
	(byte *) svs.clients, &host_client,
	sizeof (client_t), offsetof (client_t, state), offsetof (client_t, edict),
	offsetof (client_t, old_frags), offsetof (client_t, spawn_parms),
	&pr_edict_size, &host_hunklevel, &host_string_count, &host_frametime, &realtime,
	offsetof (qmodel_t, name), offsetof (qmodel_t, numsubmodels), offsetof (qmodel_t, entities),
	offsetof (qmodel_t, numleafs), offsetof (qmodel_t, leafs), sizeof (mleaf_t),
	offsetof (edict_t, free), BASE(origin), BASE(angles), BASE(modelindex), BASE(frame),
	BASE(colormap), BASE(skinnum), BASE(scale), BASE(drawflags), BASE(abslight),
	ENT(origin), ENT(angles), ENT(frame), ENT(skin), ENT(model), ENT(modelindex), ENT(scale),
	ENT(drawflags), ENT(abslight), ENT(solid), ENT(movetype), ENT(message), ENT(netname),
	GLOBAL(self), GLOBAL(SetChangeParms), GLOBAL(parm), GLOBAL(serverflags), GLOBAL(startspot),
	GLOBAL(mapname),
	GLOBAL(coop), GLOBAL(deathmatch), GLOBAL(randomclass), GLOBAL(damageScale), GLOBAL(shyRespawn),
	GLOBAL(spartanPrint), GLOBAL(meleeDamScale), GLOBAL(manaScale), GLOBAL(tomeMode),
	GLOBAL(tomeRespawn), GLOBAL(w2Respawn), GLOBAL(altRespawn), GLOBAL(fixedLevel),
	GLOBAL(autoItems), GLOBAL(dmMode), GLOBAL(easyFourth), GLOBAL(patternRunner),
	GLOBAL(max_players),
	&coop.integer, &skill.integer, &max_temp_edicts.integer,
	&coop.value, &deathmatch.value, &randomclass.value, &damageScale.value, &shyRespawn.value,
	&spartanPrint.value, &meleeDamScale.value, &manaScale.value, &tomeMode.value,
	&tomeRespawn.value, &w2Respawn.value, &altRespawn.value, &fixedLevel.value,
	&autoItems.value, &dmMode.value, &easyFourth.value, &patternRunner.value, &maxclients.value,
	MAX_MODELS, MAX_SIGNON_BUFFERS, MAX_CLIENTS, NUM_SPAWN_PARMS, MAX_MAP_LEAFS, MAX_EDICTS,
	cs_connected, cs_spawned, ss_dead, ss_loading, ss_active,
	SOLID_BSP, MOVETYPE_PUSH, svc_spawnbaseline, _PRINT_NORMAL, _PRINT_DEVEL,
	HX_FRAME_TIME
};

size_t SvSpawnHw_TargetFactsSize (void)
{
	return sizeof (SvSpawnHw_TargetFacts);
}
