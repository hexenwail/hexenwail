/* sv_ents_hw_target.c -- the facts engine/rust/src/sv_ents_hw.rs needs from
 * hwsv's headers and fixed addresses of the server storage it reads.
 * See sv_ents_hw_target.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "sv_ents_hw_target.h"

#define V(member)	offsetof (entvars_t, member)

_Static_assert (MAX_CLIENTS == 32 && UPDATE_BACKUP == 64 && UPDATE_MASK == 63,
                "HW client slots and frame ring");
_Static_assert (MAX_PACKET_ENTITIES == 64, "HW packet entity capacity");
_Static_assert (svc_playerinfo == 42 && svc_nails == 43 &&
		svc_packetentities == 47 && svc_deltapacketentities == 48 &&
		svc_update_inv == 58 && svc_packmissile == 67 &&
		svc_player_sound == 73, "HW entity and inventory opcodes");

_Static_assert (FL_CLASS_DEPENDENT == (1 << 21) && MAX_PLAYER_CLASS == 6 && MAX_QPATH == 64,
                "HW class-dependent model paths");
_Static_assert (U_ORIGIN1 == (1 << 9) && U_ORIGIN2 == (1 << 10) && U_ORIGIN3 == (1 << 11) &&
		U_ANGLE2 == (1 << 12) && U_FRAME == (1 << 13) && U_REMOVE == (1 << 14) &&
		U_MOREBITS == (1 << 15) && U_ANGLE1 == (1 << 0) && U_ANGLE3 == (1 << 1) &&
		U_SCALE == (1 << 2) && U_COLORMAP == (1 << 3) && U_SKIN == (1 << 4) &&
		U_EFFECTS == (1 << 5) && U_MODEL16 == (1 << 6) && U_MOREBITS2 == (1 << 7) &&
		U_MODEL == (1 << 16) && U_SOUND == (1 << 17) && U_DRAWFLAGS == (1 << 18) &&
		U_ABSLIGHT == (1 << 19) && U_ALPHA == (1 << 20),
		"HW entity delta flags");
_Static_assert (PF_MSEC == (1 << 0) && PF_COMMAND == (1 << 1) && PF_VELOCITY1 == (1 << 2) &&
		PF_VELOCITY2 == (1 << 3) && PF_VELOCITY3 == (1 << 4) && PF_MODEL == (1 << 5) &&
		PF_SKINNUM == (1 << 6) && PF_EFFECTS == (1 << 7) && PF_WEAPONFRAME == (1 << 8) &&
		PF_DEAD == (1 << 9) && PF_CROUCH == (1 << 10) && PF_EFFECTS2 == (1 << 11) &&
		PF_DRAWFLAGS == (1 << 12) && PF_SCALE == (1 << 13) && PF_ABSLIGHT == (1 << 14) &&
		PF_SOUND == (1 << 15),
		"HW playerinfo flags");

const sv_ents_hw_facts_t SvEntsHw_TargetFacts =
{
	(unsigned char *) svs.clients, &sv.num_edicts,
	offsetof (entvars_t, frame), offsetof (entvars_t, scale),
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
	PROTOCOL_VERSION_HEXENWAIL_1,
	cs_spawned, EF_NODRAW, DM_SIEGE, CLASS_DWARF, HULL_CROUCH,
	ENTALPHA_DEFAULT,
	&sv_globals.defLosses
};
