/* sv_ents_hw_target.h -- the per-target facts engine/rust/src/sv_ents_hw.rs
 * reads: HexenWorld's server entity updates, engine/hexenworld/server/
 * sv_ents.c (#469 slice G).
 *
 * hwsv alone compiles this, through engine/rust/sv_ents_hw_target.c, with
 * HexenWorld's headers: entvars_t is hexenworld/shared/progdefs.h's and the
 * svc_* numbers hexenworld/shared/protocol.h's.  The edict, node and world
 * model members the port shares with world.c come from world_target.h.
 *
 * Field order is the contract with sv_ents_hw.rs's SvEntsHwFacts, and
 * engine/rust/tests/abi_layout.c checks it either side of the size_t/int
 * seam.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef SV_ENTS_HW_TARGET_H
#define SV_ENTS_HW_TARGET_H

#include <stddef.h>

typedef struct sv_ents_hw_facts_s
{
	/* qmodel_t: the world model's visible leaf count */
	size_t	model_numleafs;
	/* entvars_t members, relative to v */
	size_t	v_frame, v_scale;
	/* sizeof sv_ents.c's `static byte fatpvs[MAX_MAP_LEAFS/8]' */
	size_t	fatpvs_size;
	/* G2: entvars_t's model, relative to v; edict_t's baseline */
	size_t	v_model, edict_baseline;
	/* G2: client_t members; sizeof (client_frame_t) and its entities */
	size_t	client_protocol, client_playerclass, client_delta_sequence;
	size_t	client_frames, client_frame_size, client_frame_entities;
	/* G2: ddef_t members */
	size_t	ddef_ofs, ddef_s_name;
	/* G3: client_t's old_v and send_all_v; sizeof (entvars_t) */
	size_t	client_old_v, client_send_all_v, entvars_size;
	/* G3: the entvars_t members SV_WriteInventory diffs, relative to v, in
	 * its order (movetype and flags are world_target.h's) */
	size_t	v_health, v_level, v_intelligence, v_wisdom, v_strength;
	size_t	v_dexterity, v_teleport_time, v_bluemana, v_greenmana;
	size_t	v_experience, v_cnt_torch, v_cnt_h_boost, v_cnt_sh_boost;
	size_t	v_cnt_mana_boost, v_cnt_teleport, v_cnt_tome, v_cnt_summon;
	size_t	v_cnt_invisibility, v_cnt_glyph, v_cnt_haste, v_cnt_blast;
	size_t	v_cnt_polymorph, v_cnt_flight, v_cnt_cubeofforce;
	size_t	v_cnt_invincibility, v_artifact_active, v_artifact_low;
	size_t	v_cameramode, v_hasted, v_inventory, v_rings_active;
	size_t	v_rings_low, v_armor_amulet, v_armor_bracer, v_armor_breastplate;
	size_t	v_armor_helmet, v_ring_flight, v_ring_water, v_ring_turning;
	size_t	v_ring_regeneration, v_puzzle_inv1, v_puzzle_inv2, v_puzzle_inv3;
	size_t	v_puzzle_inv4, v_puzzle_inv5, v_puzzle_inv6, v_puzzle_inv7;
	size_t	v_puzzle_inv8, v_max_health, v_max_mana;
	/* G4: client_t members SV_WriteEntitiesToClient and
	 * SV_WritePlayersToClient read; sizeof (client_t), the stride of
	 * svs.clients */
	size_t	client_state, client_spectator, client_lastcmd, client_localtime;
	size_t	client_edict, client_spec_track, client_incoming_sequence;
	size_t	client_size;
	/* G4: the entvars_t members they read, relative to v (origin, angles,
	 * view_ofs, modelindex and hull are world_target.h's; frame, scale,
	 * model and health above) */
	size_t	v_velocity, v_skin, v_effects, v_drawflags, v_abslight;
	size_t	v_weaponframe, v_playerclass, v_colormap, v_wpn_sound;
	/* header constants: CONTENTS_SOLID, svc_nails and svc_packmissile (the
	 * svc_ names are protocol.h macros, so the members cannot be) */
	int	contents_solid, msg_nails, msg_packmissile;
	/* G2: svc_packetentities, svc_deltapacketentities, UPDATE_MASK,
	 * FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH,
	 * PROTOCOL_VERSION_HEXENWAIL_1 */
	int	msg_packetentities, msg_deltapacketentities, update_mask;
	int	fl_class_dependent, max_player_class, max_qpath, protocol_hexenwail_1;
	/* G2: the U_ bits, protocol.h */
	int	u_origin1, u_origin2, u_origin3, u_angle1, u_angle2, u_angle3;
	int	u_frame, u_remove, u_morebits, u_morebits2, u_scale, u_colormap;
	int	u_skin, u_effects, u_model16, u_model, u_sound, u_drawflags;
	int	u_abslight, u_alpha;
	/* G3: svc_update_inv and the SC1_ and SC2_ bits SV_WriteInventory sets,
	 * protocol.h */
	int	msg_update_inv;
	int	sc1_health, sc1_level, sc1_intelligence, sc1_wisdom, sc1_strength;
	int	sc1_dexterity, sc1_teleport_time, sc1_bluemana, sc1_greenmana;
	int	sc1_experience, sc1_cnt_torch, sc1_cnt_h_boost, sc1_cnt_sh_boost;
	int	sc1_cnt_mana_boost, sc1_cnt_teleport, sc1_cnt_tome, sc1_cnt_summon;
	int	sc1_cnt_invisibility, sc1_cnt_glyph, sc1_cnt_haste, sc1_cnt_blast;
	int	sc1_cnt_polymorph, sc1_cnt_flight, sc1_cnt_cubeofforce;
	int	sc1_cnt_invincibility, sc1_artifact_active, sc1_artifact_low;
	int	sc1_movetype, sc1_cameramode, sc1_hasted, sc1_inventory;
	int	sc1_rings_active;
	int	sc2_rings_low, sc2_amulet, sc2_bracer, sc2_breastplate, sc2_helmet;
	int	sc2_flight_t, sc2_water_t, sc2_turning_t, sc2_regen_t;
	int	sc2_puzzle1, sc2_puzzle2, sc2_puzzle3, sc2_puzzle4;
	int	sc2_puzzle5, sc2_puzzle6, sc2_puzzle7, sc2_puzzle8;
	int	sc2_maxhealth, sc2_maxmana, sc2_flags;
	/* G4: cs_spawned, EF_NODRAW, DM_SIEGE, CLASS_DWARF, HULL_CROUCH,
	 * MAX_CLIENTS, MAX_PACKET_ENTITIES, ENTALPHA_DEFAULT, svc_playerinfo,
	 * svc_player_sound and the PF_ bits, protocol.h */
	int	cs_spawned, ef_nodraw, dm_siege, class_dwarf, hull_crouch;
	int	max_clients, max_packet_entities, entalpha_default;
	int	msg_playerinfo, msg_player_sound;
	int	pf_msec, pf_command, pf_velocity1, pf_velocity2, pf_velocity3;
	int	pf_model, pf_skinnum, pf_effects, pf_weaponframe, pf_dead;
	int	pf_crouch, pf_effects2, pf_drawflags, pf_scale, pf_abslight;
	int	pf_sound;
} sv_ents_hw_facts_t;

extern const sv_ents_hw_facts_t	SvEntsHw_TargetFacts;

/* The fat PVS buffer SV_FatPVS fills and returns, sized by this target's
 * MAX_MAP_LEAFS. */
unsigned char	*SvEntsHw_FatPvs (void);

/* sv_ents.c's `static int sv_alpha_field_ofs = -1', which
 * SV_WriteEntitiesToClient reads and SV_ResolveAlphaField sets.  Declared
 * for hwsv in hexenworld/server/server.h. */
extern int	sv_alpha_field_ofs;

/* G4: what SV_WriteEntitiesToClient and SV_WritePlayersToClient read from
 * the server's own globals, at call time: svs.clients, sv.num_edicts,
 * pr_edict_size, dmMode.integer, and SV_PROGS_HAVE_SIEGE (whether
 * sv_globals.defLosses is set) as 0 or 1. */
unsigned char	*SvEntsHw_Clients (void);
int		SvEntsHw_NumEdicts (void);
int		SvEntsHw_EdictSize (void);
int		SvEntsHw_DmMode (void);
int		SvEntsHw_ProgsHaveSiege (void);

#endif	/* SV_ENTS_HW_TARGET_H */
