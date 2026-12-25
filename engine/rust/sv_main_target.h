/* sv_main_target.h -- the facts engine/rust/src/sv_main_*.rs read from
 * Hexen II's headers and server state.  sv_main_sound.rs: the protocol
 * constants of the sound and particle messages, sv.datagram and
 * sv.sound_precache.  sv_main_ents.rs: the entity-update layouts and
 * constants, the client and server state it reads, and the fat PVS buffer.
 *
 * Hexen II only: HexenWorld's server has its own sv_main.c, and no
 * sv_protocol.  CMake compiles this into the targets that link the
 * sv_main_sound feature, hexenwail and h2ded.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_MAIN_TARGET_H
#define SV_MAIN_TARGET_H

#include <stddef.h>

typedef struct sv_main_target_facts_s
{
	/* protocol.h's svc_* message numbers, named msg_* here because the
	 * svc_* names are those macros */
	int	msg_particle, msg_particle2, msg_particle3, msg_particle4;
	int	msg_sound, msg_stopsound, msg_stopsound_large;
	int	msg_sound_update_pos, msg_sound_update_pos_large;
	/* svc_sound's field mask and limits */
	int	snd_volume, snd_attenuation, snd_overflow, snd_overflow2;
	int	snd_largeentity, snd_max_packed_entity, default_sound_packet_volume;
	/* quakedef.h's per-protocol limits */
	int	max_datagram, max_datagram_old, max_datagram_114;
	int	max_msglen, max_msglen_old;
	int	max_sounds, max_sounds_old, max_sounds_h2mp, max_sounds_uh2;
	/* protocol.h's versions */
	int	protocol_raven_111, protocol_uh2_114, protocol_hexenwail_1;
	/* DEFAULT_SOUND_PACKET_ATTENUATION, a double literal in the C */
	double	default_sound_packet_attenuation;
} sv_main_target_facts_t;

extern const sv_main_target_facts_t	SvMain_TargetFacts;

struct sizebuf_s	*SvMain_Datagram (void);	/* &sv.datagram */
const char		**SvMain_SoundPrecache (void);	/* sv.sound_precache */

/* Rust returns the failed argument, not a formatted diagnostic. */
typedef enum
{
	SV_SOUND_OK,
	SV_SOUND_BAD_VOLUME,
	SV_SOUND_BAD_ATTENUATION,
	SV_SOUND_BAD_CHANNEL
} sv_sound_result_t;
struct edict_s;
sv_sound_result_t SvMain_TryStartSound (struct edict_s *entity, int channel,
					const char *sample, int volume, float attenuation);

/* sv_main_ents.rs (#469 slice B) */
typedef struct sv_main_ents_facts_s
{
	/* entvars_t members, relative to v */
	size_t	v_effects, v_model, v_colormap, v_skin, v_drawflags, v_frame;
	size_t	v_scale, v_abslight, v_cameramode;
	/* edict_t's baseline (an entity_state_t), and client_t members */
	size_t	edict_baseline;
	size_t	client_size, client_playerclass, client_current_frame;
	size_t	client_last_frame, client_current_sequence, client_last_sequence;
	/* qmodel_t's numleafs */
	size_t	model_numleafs;
	/* the reference-frame layouts sv_main_ents.rs mirrors, checked against
	 * these by its harness: sizeof entity_state_t, entity_state2_t,
	 * client_frames_t and client_state2_t, and client_frames_t's count */
	size_t	entity_state_size, entity_state2_size, client_frames_size;
	size_t	client_state2_size, client_frames_count;
	/* header constants */
	int	max_client_states, max_frames, clear_limit, max_clear_edicts_per_msg;
	int	ent_cleared, ef_nodraw, ef_muzzleflash, fl_client, fl_class_dependent;
	int	movetype_flymissile, movetype_bouncemissile, movetype_bounce, movetype_step;
	int	contents_solid, entalpha_default, max_qpath;
	int	msg_reference, msg_clear_edicts;
	int	u_morebits, u_origin1, u_angle1, u_angle2, u_angle3, u_nolerp, u_frame;
	int	u_signal, u_model, u_clear_ent, u_longentity, u_morebits2, u_skin;
	int	u_effects, u_scale, u_colormap, u_alpha;
	size_t	v_nextthink, edict_sendinterval;
} sv_main_ents_facts_t;

extern const sv_main_ents_facts_t	SvMainEnts_TargetFacts;

struct edict_s		*SvMain_Edicts (void);		/* sv.edicts */
int			SvMain_NumEdicts (void);	/* sv.num_edicts */
int			SvMain_EdictSize (void);	/* pr_edict_size */
struct qmodel_s		*SvMain_WorldModel (void);	/* sv.worldmodel */
void			*SvMain_States (void);		/* sv.states */
struct client_s		*SvMain_Clients (void);		/* svs.clients */
int			SvMain_Protocol (void);		/* sv_protocol */
int			SvMain_JSProtocol19 (int protocol);
/* sv_update_player, _monsters, _missiles, _misc and sv_netsort .integer */
int			SvMain_UpdatePlayer (void);
int			SvMain_UpdateMonsters (void);
int			SvMain_UpdateMissiles (void);
int			SvMain_UpdateMisc (void);
int			SvMain_NetSort (void);
/* the fat PVS: C storage, MAX_MAP_LEAFS/8 bytes */
unsigned char		*SvMain_FatPvs (void);
size_t			SvMain_FatPvsSize (void);

/* sv_main_datagram.rs (#469 slice C) */
typedef struct sv_main_datagram_facts_s
{
	/* protocol.h's svc_* message numbers */
	int	msg_damage, msg_setangle, msg_clientdata, msg_update_inv;
	int	msg_time, msg_nop, msg_updatefrags, msg_signonnum;
	/* protocol.h's SU_* clientdata bits */
	int	su_viewheight, su_idealpitch, su_idealroll;
	int	su_punch1, su_velocity1;
	int	su_onground, su_weaponframe, su_armor, su_weapon;
	/* protocol.h's SC1_* inventory bits */
	int	sc1_health, sc1_level, sc1_intelligence, sc1_wisdom, sc1_strength;
	int	sc1_dexterity, sc1_weapon, sc1_bluemana, sc1_greenmana;
	int	sc1_experience, sc1_cnt_torch, sc1_cnt_h_boost, sc1_cnt_sh_boost;
	int	sc1_cnt_mana_boost, sc1_cnt_teleport, sc1_cnt_tome, sc1_cnt_summon;
	int	sc1_cnt_invisibility, sc1_cnt_glyph, sc1_cnt_haste, sc1_cnt_blast;
	int	sc1_cnt_polymorph, sc1_cnt_flight, sc1_cnt_cubeofforce;
	int	sc1_cnt_invincibility, sc1_artifact_active, sc1_artifact_low;
	int	sc1_movetype, sc1_cameramode, sc1_hasted, sc1_inventory;
	int	sc1_rings_active;
	/* protocol.h's SC2_* inventory bits */
	int	sc2_rings_low, sc2_amulet, sc2_bracer, sc2_breastplate, sc2_helmet;
	int	sc2_flight_t, sc2_water_t, sc2_turning_t, sc2_regen_t;
	int	sc2_haste_t, sc2_tome_t;
	int	sc2_puzzle1, sc2_puzzle2, sc2_puzzle3, sc2_puzzle4;
	int	sc2_puzzle5, sc2_puzzle6, sc2_puzzle7, sc2_puzzle8;
	int	sc2_maxhealth, sc2_maxmana, sc2_flags, sc2_obj, sc2_obj2;
	/* quakedef.h's MAX_INVENTORY_EX; server.h's FL_ONGROUND */
	int	max_inventory_ex, fl_onground;
	/* entvars_t members, relative to v */
	size_t	edict_v, entvars_size;
	size_t	v_dmg_take, v_dmg_save, v_dmg_inflictor;
	size_t	v_origin, v_mins, v_maxs;
	size_t	v_fixangle, v_angles, v_view_ofs, v_idealpitch, v_idealroll;
	size_t	v_punchangle, v_velocity;
	size_t	v_weaponframe, v_armorvalue, v_weaponmodel, v_flags;
	size_t	v_health, v_level, v_intelligence, v_wisdom, v_strength;
	size_t	v_dexterity, v_weapon, v_bluemana, v_greenmana, v_experience;
	size_t	v_cnt_torch, v_cnt_h_boost, v_cnt_sh_boost, v_cnt_mana_boost;
	size_t	v_cnt_teleport, v_cnt_tome, v_cnt_summon, v_cnt_invisibility;
	size_t	v_cnt_glyph, v_cnt_haste, v_cnt_blast, v_cnt_polymorph;
	size_t	v_cnt_flight, v_cnt_cubeofforce, v_cnt_invincibility;
	size_t	v_artifact_active, v_artifact_low, v_movetype, v_cameramode;
	size_t	v_hasted, v_inventory, v_rings_active, v_rings_low;
	size_t	v_armor_amulet, v_armor_bracer, v_armor_breastplate, v_armor_helmet;
	size_t	v_ring_flight, v_ring_water, v_ring_turning, v_ring_regeneration;
	size_t	v_haste_time, v_tome_time;
	size_t	v_puzzle_inv1, v_puzzle_inv2, v_puzzle_inv3, v_puzzle_inv4;
	size_t	v_puzzle_inv5, v_puzzle_inv6, v_puzzle_inv7, v_puzzle_inv8;
	size_t	v_max_health, v_max_mana, v_frags;
	/* client_t members */
	size_t	client_size, client_old_v, client_send_all_v, client_edict;
	size_t	client_message, client_datagram, client_netconnection;
	size_t	client_active, client_spawned, client_signon_buffer;
	size_t	client_sendsignon, client_last_message, client_dropasap;
	size_t	client_old_frags, client_info_mask, client_info_mask2;
	size_t	client_name, client_ex_inventory;
	/* ex_inventory_page_t members */
	size_t	ex_changed_items, ex_new_items, ex_item_cnt, ex_item_id, ex_next;
} sv_main_datagram_facts_t;

extern const sv_main_datagram_facts_t	SvMainDatagram_TargetFacts;

struct client_s	**SvMain_HostClient (void);	/* &host_client */
int		SvMain_MaxClients (void);	/* svs.maxclients */
struct sizebuf_s *SvMain_ReliableDatagram (void);	/* &sv.reliable_datagram */
double		SvMain_Time (void);		/* sv.time */
int		SvMain_DatagramDropped (void);	/* sv_datagram_dropped */
void		SvMain_SetDatagramDropped (int v);
unsigned int	SvMain_InfoMask (void);		/* info_mask, sv_main.c */
unsigned int	SvMain_InfoMask2 (void);	/* info_mask2, sv_main.c */
int		SvMain_MaxDatagramCvar (void);	/* sv_maxdatagram.integer */
double		SvMain_Realtime (void);		/* realtime */

/* sv_main_connect.rs (#469 slice D) */
typedef struct sv_main_connect_facts_s
{
	/* protocol.h's versions */
	int	protocol_raven_111, protocol_raven_112, protocol_uqe_113;
	int	protocol_uh2_114, protocol_hexenwail_1;
	/* svc_* message numbers, named msg_* here because the
	 * svc_* names are those macros */
	int	msg_print, msg_serverinfo, msg_cdtrack, msg_midi_name, msg_mod_name;
	int	msg_skybox, msg_setview, msg_signonnum, msg_spawnbaseline, msg_stufftext;
	/* protocol.h's game types */
	int	game_coop, game_deathmatch;
	/* quakedef.h / server.h constants */
	int	max_models, max_sounds, max_qpath;
	int	max_signon_size, max_signon_buffers, num_spawn_parms;
	int	entalpha_default;
	/* ENGINE_VERSION, a double literal in the C */
	double	engine_version;
	/* qmodel_t model effects: 1 when the target compiles the
	 * !SERVERONLY && GLQUAKE block of SV_SendServerinfo, else 0.
	 * The two offsets are only read when model_effects is 1. */
	int	model_effects;
	size_t	qmodel_ex_flags, qmodel_glow_settings;
	/* client_t's layout */
	size_t	client_size, client_message, client_msgbuf, client_msgbuf_size;
	size_t	client_datagram, client_datagram_buf, client_datagram_buf_size;
	size_t	client_netconnection, client_spawn_parms, client_name, client_name_size;
	size_t	client_active, client_spawned, client_send_all_v, client_signon_buffer;
	size_t	client_edict, client_ex_inventory, client_sendsignon;
	size_t	client_state2_size;
	/* edict_t's v and baseline, and entvars_t members relative to v */
	size_t	edict_v, edict_baseline;
	/* edict_t's free (NOT in entvars_t), then entvars_t members relative to v */
	size_t	edict_free;
	size_t	v_origin, v_angles, v_frame, v_skin, v_scale, v_drawflags;
	size_t	v_abslight, v_model, v_modelindex;
	/* entity_state_t members, relative to baseline */
	size_t	es_origin, es_angles, es_modelindex, es_frame, es_colormap;
	size_t	es_skin, es_scale, es_drawflags, es_abslight, es_alpha;
	size_t	es_clearcount;
	/* ex_item_t's layout */
	size_t	ex_item_id, ex_item_icon;
} sv_main_connect_facts_t;

extern const sv_main_connect_facts_t	SvMainConnect_TargetFacts;

int			SvMain_Coop (void);		/* coop.integer */
int			SvMain_Deathmatch (void);	/* deathmatch.integer */
int			SvMain_KingOfHill (void);	/* sv_kingofhill */
int			SvMain_LoadGame (void);		/* sv.loadgame */
unsigned short		SvMain_PrecacheCRC (void);	/* pr_crc */
struct sizebuf_s	*SvMain_Signon (void);		/* &sv.signon */
unsigned char		*SvMain_SignonBufs (void);	/* sv.signon_bufs */
int			SvMain_NumSignonBuffers (void);	/* sv.num_signon_buffers */
void			SvMain_SetNumSignonBuffers (int v);
int			SvMain_SignonSize (int i);	/* sv.signon_size[i] */
void			SvMain_SetSignonSize (int i, int v);
const char		**SvMain_ModelPrecache (void);	/* sv.model_precache */
int			SvMain_NumExItems (void);	/* sv.num_ex_items */
void			*SvMain_ExItems (void);		/* sv.ex_items */
unsigned char		SvMain_CdTrack (void);		/* sv.cd_track */
const char		*SvMain_MidiName (void);	/* sv.midi_name */
const char		*SvMain_ModName (void);		/* sv.mod_name */
const char		*SvMain_Skybox (void);		/* sv.skybox */
int			*SvMain_NetActiveConnections (void); /* &net_activeconnections */
struct qmodel_s		**SvMain_Models (void);		/* sv.models */
int			SvMain_IsDedicated (void);	/* isDedicated */

typedef enum
{
	SV_RESERVE_OK,
	SV_RESERVE_TOO_LARGE,
	SV_RESERVE_FULL
} sv_reserve_result_t;
sv_reserve_result_t SvMain_TryReserveSignonSpace (int length);

typedef enum
{
	SV_BASELINE_OK,
	SV_BASELINE_MODEL_LIMIT,
	SV_BASELINE_FULL
} sv_baseline_result_t;
sv_baseline_result_t SvMain_TryCreateBaseline (void);
void SV_CreateBaseline (void);

/* E1 / slice E: sv_main_inv.rs (#469 slice E, unit E1) -- the extended
 * inventory pages, the worldspawn sky, the level name and the savegame
 * stdio helpers. */
typedef struct sv_main_inv_facts_s
{
	/* quakedef.h's MAX_INVENTORY_EX, MAX_INVENTORY_EX_PAGES, MAX_CLIENTS;
	 * stdio.h's EOF */
	int	max_inventory_ex, max_inventory_ex_pages, max_clients, eof;
	/* ex_inventory_page_t's layout */
	size_t	ex_size, ex_id, ex_client_id, ex_changed_items, ex_new_items;
	size_t	ex_item_id, ex_item_cnt, ex_next;
	/* client_t members */
	size_t	client_size, client_active, client_ex_inventory;
	/* edict_t's v, and entvars_t's message and netname relative to v */
	size_t	edict_v, v_message, v_netname;
	/* qmodel_t's entities (the target's own qmodel_t: gl_model.h,
	 * model.h or sv_model.h), and sizeof sv.skybox */
	size_t	qmodel_entities, skybox_size;
} sv_main_inv_facts_t;

extern const sv_main_inv_facts_t	SvMainInv_TargetFacts;

void		*SvMain_InventoryPages (void);	/* sv.ex_inventory_pages */
int		*SvMain_NextPageId (void);	/* &sv.next_page_id */
char		*SvMain_SkyboxBuf (void);	/* sv.skybox, for writing */
int		*SvMain_ServerFlags (void);	/* &svs.serverflags */
float		*SvMain_GlobalServerFlags (void); /* sv_globals.serverflags */
int		SvMain_HostStringCount (void);	/* host_string_count */
char		*SvMain_ComToken (void);	/* com_token */
/* sv_main_spawn.rs (E2 / slice E of #469): SV_SpawnServer and the map_checks
 * readout.  Every server_t, server_static_t, client_t, edict_t, entvars_t,
 * dprograms_t, dfunction_t, sv_globals_t, qmodel_t and texture_t member is
 * an offset into the object the matching accessor below returns.  The two
 * build facts stand in for SV_SpawnServer's `#if !defined(SERVERONLY)' and
 * `#ifdef GLQUAKE' arms: this file is compiled per target, so it answers
 * them for the target, and the one Rust archive branches on the answer. */

/* sv_main.c's map_checks status, for SV_PrintMapCheck (sv_main_variadic.c) */
typedef enum
{
	MAPCHECK_FAILED,
	MAPCHECK_PARTIAL,
	MAPCHECK_OK,
	MAPCHECK_NA		/* passes because it does not apply here */
} mapcheck_t;

/* C-variadic, so it stays C (sv_main_variadic.c); sv_main_spawn.rs calls it */
void	SV_PrintMapCheck (mapcheck_t status, const char *format, ...);

typedef struct sv_main_spawn_facts_s
{
	/* 1 when this target compiles SV_SpawnServer's !SERVERONLY arms (the
	 * loading plaque, scr_centertime_off) and SV_PrintMapChecklist's sky
	 * texture block; 1 when it compiles the GLQUAKE flush_textures line */
	int	client_build, glquake_build;
	/* printsys.h's flags, the mapcheck_t values */
	int	print_normal, print_devel, print_safe;
	int	mapcheck_failed, mapcheck_partial, mapcheck_ok, mapcheck_na;
	/* header constants */
	int	protocol_uh2_114, protocol_hexenwail_1;
	int	min_edicts, max_edicts, max_models, max_qpath, max_ospath;
	int	max_signon_size, max_signon_buffers, max_items_ex, max_inventory_ex_pages;
	int	solid_bsp, movetype_push, ss_loading, ss_active;
	/* server_t, relative to &sv */
	size_t	sv_active, sv_paused, sv_time, sv_name, sv_name_size;
	size_t	sv_midi_name, sv_mod_name, sv_mod_name_size, sv_cd_track;
	size_t	sv_startspot, sv_startspot_size, sv_modelname, sv_modelname_size;
	size_t	sv_worldmodel, sv_model_precache, sv_models, sv_sound_precache;
	size_t	sv_states, sv_num_edicts, sv_edicts, sv_state;
	size_t	sv_datagram, sv_datagram_buf, sv_datagram_buf_size;
	size_t	sv_reliable_datagram, sv_reliable_datagram_buf, sv_reliable_datagram_buf_size;
	size_t	sv_signon, sv_num_signon_buffers, sv_signon_size, sv_signon_bufs;
	size_t	sv_ex_items, sv_ex_inventory_pages, sv_num_ex_items;
	/* server_t's mapchecks, relative to &sv */
	size_t	mc_active, mc_numwarnings, mc_changelevel, mc_changespot;
	size_t	mc_trigger_changelevel, mc_valid_changelevel, mc_intermission;
	size_t	mc_skill_triggers, mc_coop_spawns, mc_dm_spawns, mc_sp_spawns;
	size_t	mc_skill_ents;
	/* server_static_t, relative to &svs */
	size_t	svs_maxclients, svs_clients, svs_serverflags, svs_changelevel_issued;
	/* client_t */
	size_t	client_size, client_active, client_edict, client_send_all_v;
	size_t	client_ex_inventory;
	/* edict_t, then entvars_t relative to v */
	size_t	edict_free, edict_freetime, edict_v;
	size_t	v_model, v_modelindex, v_solid, v_movetype, v_message;
	/* sizebuf_t's name and cursize */
	size_t	sizebuf_name, sizebuf_cursize;
	/* the hunk allocations' element sizes, and ex_item_t */
	size_t	client_state2_size, ex_item_size, ex_item_id, ex_item_icon;
	size_t	ex_inventory_page_size;
	/* dprograms_t and dfunction_t */
	size_t	progs_numfunctions, progs_entityfields;
	size_t	function_size, function_first_statement;
	/* sv_globals_t's pointer members */
	size_t	g_coop, g_deathmatch, g_randomclass, g_mapname, g_startspot;
	size_t	g_serverflags;
	/* qmodel_t */
	size_t	qmodel_name, qmodel_numsubmodels, qmodel_lightdata;
	size_t	qmodel_visdata, qmodel_entities;
	/* qmodel_t's texture list and texture_t: read only when client_build
	 * is 1 (h2ded's sv_model.h has neither), and 0 otherwise */
	size_t	qmodel_numtextures, qmodel_textures;
	size_t	texture_name, texture_width, texture_height;
	/* sizeof localmodels[0] */
	size_t	localmodel_size;
} sv_main_spawn_facts_t;

extern const sv_main_spawn_facts_t	SvMainSpawn_TargetFacts;

unsigned char	*SvMainSpawn_Server (void);		/* &sv */
unsigned char	*SvMainSpawn_Static (void);		/* &svs */
unsigned char	*SvMainSpawn_Globals (void);		/* &sv_globals */
unsigned char	*SvMainSpawn_Progs (void);		/* progs */
unsigned char	*SvMainSpawn_Functions (void);		/* pr_functions */
int		*SvMainSpawn_PhysicsWalk (void);	/* &sv_physics_walk */
int		*SvMainSpawn_CurrentSkill (void);	/* &current_skill */
double		*SvMainSpawn_HostFrametime (void);	/* &host_frametime */
int		*SvMainSpawn_Protocol (void);		/* &sv_protocol */
int		SvMainSpawn_ProtocolUserset (void);	/* sv_protocol_userset */
int		*SvMainSpawn_MaxEdicts (void);		/* &sv_max_edicts */
char		*SvMainSpawn_LocalModels (void);	/* localmodels[0] */
const char	*SvMainSpawn_GamedirNoPath (void);	/* fs_gamedir_nopath */
unsigned char	**SvMainSpawn_HostClient (void);	/* &host_client */
int		SvMainSpawn_EdictSize (void);		/* pr_edict_size */
/* SV_SpawnServer's `static char dummy[8]', entry 0 of both precache lists:
 * C storage, one object for the life of the process, as the C's was */
char		*SvMainSpawn_PrecacheDummy (void);
/* the cvars, each read where the C reads it */
const char	*SvMainSpawn_HostnameString (void);	/* hostname.string */
int		SvMainSpawn_CoopInteger (void);		/* coop.integer */
float		SvMainSpawn_CoopValue (void);		/* coop.value */
float		SvMainSpawn_DeathmatchValue (void);	/* deathmatch.value */
int		SvMainSpawn_SkillInteger (void);	/* skill.integer */
int		SvMainSpawn_MapChecksInteger (void);	/* map_checks.integer */
int		SvMainSpawn_DeveloperInteger (void);	/* developer.integer */
float		SvMainSpawn_MaxEdictsValue (void);	/* max_edicts.value */
int		SvMainSpawn_MaxTempEdictsInteger (void); /* max_temp_edicts.integer */
float		SvMainSpawn_RandomclassValue (void);	/* randomclass.value */
/* client builds' globals and calls; NULL, and calls that do nothing, in
 * h2ded, where sv_main_spawn.rs never reaches them (client_build is 0) */
float		*SvMainSpawn_CenterTimeOff (void);	/* &scr_centertime_off */
int		*SvMainSpawn_TotalLoadingSize (void);	/* &total_loading_size */
int		*SvMainSpawn_CurrentLoadingSize (void);	/* &current_loading_size */
int		*SvMainSpawn_LoadingStage (void);	/* &loading_stage */
void		SvMainSpawn_ShowLoadingSize (void);	/* D_ShowLoadingSize () */
void		SvMainSpawn_EndLoadingPlaque (void);	/* SCR_EndLoadingPlaque () */
/* GLQUAKE's &flush_textures; NULL elsewhere (glquake_build is 0) */
int		*SvMainSpawn_FlushTextures (void);

/* sv_main_init.rs (#469 slice F): SV_Init, SV_Protocol_f, Max_Edicts_f,
 * SV_Edicts and Sv_Edicts_f.  Besides the constants and layouts, the facts
 * carry the address of every cvar SV_Init registers, one field per cvar, so
 * the Rust registers the C's own objects (most are defined in other files,
 * and sv_main.c's are its own; see sv_main_target.c). */
typedef struct sv_main_init_facts_s
{
	/* printsys.h's flags */
	int	print_normal, print_safe, print_termonly;
	int	print_diag_sys;	/* zero on the dedicated server */
	/* protocol.h's versions */
	int	protocol_raven_111, protocol_raven_112, protocol_uqe_113;
	int	protocol_uh2_114, protocol_hexenwail_1;
	/* quakedef.h's MAX_MODELS and HW_VERSION_NUM; quakefs.h's FS_USERDIR */
	int	max_models, hw_version_num, fs_userdir;
	/* sizeof localmodels[0] */
	size_t	localmodel_size;
	/* edict_t's v, then entvars_t members relative to v */
	size_t	edict_v, v_nextthink, v_classname, v_model, v_think, v_touch, v_use;
	/* dfunction_t */
	size_t	function_size, function_s_name;
	/* the cvars, in the order SV_Init registers them */
	struct cvar_s	*sv_maxvelocity, *sv_gravity, *sv_friction, *sv_edgefriction;
	struct cvar_s	*sv_stopspeed, *sv_maxspeed, *sv_accelerate, *sv_altnoclip;
	struct cvar_s	*sv_idealpitchscale, *sv_idealrollscale, *sv_aim, *sv_nostep;
	struct cvar_s	*sv_walkpitch, *sv_gameplayfix_elevators, *sv_freezenonclients;
	struct cvar_s	*max_edicts, *sv_maxdatagram, *sv_cheats, *sv_gameplayfix_random;
	struct cvar_s	*pr_checkextension, *hexenwail_version, *sv_flypitch;
	struct cvar_s	*sv_debugmovestep, *sv_sound_distance, *sv_update_player;
	struct cvar_s	*sv_update_monsters, *sv_update_missiles, *sv_update_misc;
	struct cvar_s	*sv_netsort, *sv_ce_scale, *sv_ce_max_size;
} sv_main_init_facts_t;

extern const sv_main_init_facts_t	SvMainInit_TargetFacts;

int		SvMainInit_Active (void);		/* sv.active */
int		*SvMainInit_ProtocolUserset (void);	/* &sv_protocol_userset */
int		*SvMainInit_KingOfHill (void);		/* &sv_kingofhill */
int		SvMainInit_Argc (void);			/* com_argc */
char		**SvMainInit_Argv (void);		/* com_argv */

#endif	/* SV_MAIN_TARGET_H */
