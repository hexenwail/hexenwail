/* sv_ents_hw_target.c -- the facts engine/rust/src/sv_ents_hw.rs needs from
 * hwsv's own headers, the fat PVS storage, the alpha field offset and the
 * server globals it reads.  See sv_ents_hw_target.h.  Nothing here is game
 * logic: each value is an offsetof, a sizeof, a header constant or a global
 * read as it stands.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

#define V(member)	offsetof (entvars_t, member)

/* sv_ents.c's `static byte fatpvs[MAX_MAP_LEAFS/8]' */
static byte	fatpvs[MAX_MAP_LEAFS/8];

/* sv_ents.c's `static int sv_alpha_field_ofs = -1' (slice G2) */
int	sv_alpha_field_ofs = -1;

const sv_ents_hw_facts_t SvEntsHw_TargetFacts =
{
	offsetof (qmodel_t, numleafs),
	offsetof (entvars_t, frame), offsetof (entvars_t, scale),
	sizeof (fatpvs),
	offsetof (entvars_t, model), offsetof (edict_t, baseline),
	offsetof (client_t, protocol), offsetof (client_t, playerclass),
	offsetof (client_t, delta_sequence),
	offsetof (client_t, frames), sizeof (client_frame_t),
	offsetof (client_frame_t, entities),
	offsetof (ddef_t, ofs), offsetof (ddef_t, s_name),
	offsetof (client_t, old_v), offsetof (client_t, send_all_v),
	sizeof (entvars_t),
	V(health), V(level), V(intelligence), V(wisdom), V(strength),
	V(dexterity), V(teleport_time), V(bluemana), V(greenmana),
	V(experience), V(cnt_torch), V(cnt_h_boost), V(cnt_sh_boost),
	V(cnt_mana_boost), V(cnt_teleport), V(cnt_tome), V(cnt_summon),
	V(cnt_invisibility), V(cnt_glyph), V(cnt_haste), V(cnt_blast),
	V(cnt_polymorph), V(cnt_flight), V(cnt_cubeofforce),
	V(cnt_invincibility), V(artifact_active), V(artifact_low),
	V(cameramode), V(hasted), V(inventory), V(rings_active),
	V(rings_low), V(armor_amulet), V(armor_bracer), V(armor_breastplate),
	V(armor_helmet), V(ring_flight), V(ring_water), V(ring_turning),
	V(ring_regeneration), V(puzzle_inv1), V(puzzle_inv2), V(puzzle_inv3),
	V(puzzle_inv4), V(puzzle_inv5), V(puzzle_inv6), V(puzzle_inv7),
	V(puzzle_inv8), V(max_health), V(max_mana),
	offsetof (client_t, state), offsetof (client_t, spectator),
	offsetof (client_t, lastcmd), offsetof (client_t, localtime),
	offsetof (client_t, edict), offsetof (client_t, spec_track),
	offsetof (client_t, netchan.incoming_sequence),
	sizeof (client_t),
	V(velocity), V(skin), V(effects), V(drawflags), V(abslight),
	V(weaponframe), V(playerclass), V(colormap), V(wpn_sound),
	CONTENTS_SOLID, svc_nails, svc_packmissile,
	svc_packetentities, svc_deltapacketentities, UPDATE_MASK,
	FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH,
	PROTOCOL_VERSION_HEXENWAIL_1,
	U_ORIGIN1, U_ORIGIN2, U_ORIGIN3, U_ANGLE1, U_ANGLE2, U_ANGLE3,
	U_FRAME, U_REMOVE, U_MOREBITS, U_MOREBITS2, U_SCALE, U_COLORMAP,
	U_SKIN, U_EFFECTS, U_MODEL16, U_MODEL, U_SOUND, U_DRAWFLAGS,
	U_ABSLIGHT, U_ALPHA,
	svc_update_inv,
	SC1_HEALTH, SC1_LEVEL, SC1_INTELLIGENCE, SC1_WISDOM, SC1_STRENGTH,
	SC1_DEXTERITY, SC1_TELEPORT_TIME, SC1_BLUEMANA, SC1_GREENMANA,
	SC1_EXPERIENCE, SC1_CNT_TORCH, SC1_CNT_H_BOOST, SC1_CNT_SH_BOOST,
	SC1_CNT_MANA_BOOST, SC1_CNT_TELEPORT, SC1_CNT_TOME, SC1_CNT_SUMMON,
	SC1_CNT_INVISIBILITY, SC1_CNT_GLYPH, SC1_CNT_HASTE, SC1_CNT_BLAST,
	SC1_CNT_POLYMORPH, SC1_CNT_FLIGHT, SC1_CNT_CUBEOFFORCE,
	SC1_CNT_INVINCIBILITY, SC1_ARTIFACT_ACTIVE, SC1_ARTIFACT_LOW,
	SC1_MOVETYPE, SC1_CAMERAMODE, SC1_HASTED, SC1_INVENTORY,
	SC1_RINGS_ACTIVE,
	SC2_RINGS_LOW, SC2_AMULET, SC2_BRACER, SC2_BREASTPLATE, SC2_HELMET,
	SC2_FLIGHT_T, SC2_WATER_T, SC2_TURNING_T, SC2_REGEN_T,
	SC2_PUZZLE1, SC2_PUZZLE2, SC2_PUZZLE3, SC2_PUZZLE4,
	SC2_PUZZLE5, SC2_PUZZLE6, SC2_PUZZLE7, SC2_PUZZLE8,
	SC2_MAXHEALTH, SC2_MAXMANA, SC2_FLAGS,
	cs_spawned, EF_NODRAW, DM_SIEGE, CLASS_DWARF, HULL_CROUCH,
	MAX_CLIENTS, MAX_PACKET_ENTITIES, ENTALPHA_DEFAULT,
	svc_playerinfo, svc_player_sound,
	PF_MSEC, PF_COMMAND, PF_VELOCITY1, PF_VELOCITY2, PF_VELOCITY3,
	PF_MODEL, PF_SKINNUM, PF_EFFECTS, PF_WEAPONFRAME, PF_DEAD,
	PF_CROUCH, PF_EFFECTS2, PF_DRAWFLAGS, PF_SCALE, PF_ABSLIGHT,
	PF_SOUND
};

unsigned char *SvEntsHw_FatPvs (void)	{ return fatpvs; }

/* slice G4 */
unsigned char *SvEntsHw_Clients (void)	{ return (unsigned char *) svs.clients; }
int SvEntsHw_NumEdicts (void)		{ return sv.num_edicts; }
int SvEntsHw_EdictSize (void)		{ return pr_edict_size; }
int SvEntsHw_DmMode (void)		{ return dmMode.integer; }
int SvEntsHw_ProgsHaveSiege (void)	{ return SV_PROGS_HAVE_SIEGE ? 1 : 0; }
