/*
 * sv_ents_hw_g3.c -- the C original of HexenWorld's inventory update, moved
 * verbatim out of engine/hexenworld/server/sv_ents.c: SV_WriteInventory, the
 * SC1/SC2 diff of a client's entvars against the copy it last sent, with the
 * commented-out weapon, haste and tome lines that sit in it.  The
 * differential harness beside this file includes it; no engine target
 * compiles it.  The engine's implementation is engine/rust/src/sv_ents_hw.rs
 * (#469 slice G3).
 *
 * (from sv_ents.c -- server entities handling)
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/* sv_ents.c's own include, quakedef.h, comes from the harness, and so do sv
 * and the engine functions this calls. */

void SV_WriteInventory (client_t *host_cl, edict_t *ent, sizebuf_t *msg)
{
	int		sc1, sc2;
	byte	test;

	if (host_cl->send_all_v)
	{
		sc1 = sc2 = 0xffffffff;
		host_cl->send_all_v = false;
	}
	else
	{
		sc1 = sc2 = 0;

		if (ent->v.health != host_cl->old_v.health)
			sc1 |= SC1_HEALTH;
		if (ent->v.level != host_cl->old_v.level)
			sc1 |= SC1_LEVEL;
		if (ent->v.intelligence != host_cl->old_v.intelligence)
			sc1 |= SC1_INTELLIGENCE;
		if (ent->v.wisdom != host_cl->old_v.wisdom)
			sc1 |= SC1_WISDOM;
		if (ent->v.strength != host_cl->old_v.strength)
			sc1 |= SC1_STRENGTH;
		if (ent->v.dexterity != host_cl->old_v.dexterity)
			sc1 |= SC1_DEXTERITY;
		if (ent->v.teleport_time > sv.time)
		{
		//	Con_Printf ("Teleport_time>time, sending bit\n");
			sc1 |= SC1_TELEPORT_TIME;
		//	ent->v.teleport_time = 0;
		}

//		if (ent->v.weapon != host_cl->old_v.weapon)
//			sc1 |= SC1_WEAPON;
		if (ent->v.bluemana != host_cl->old_v.bluemana)
			sc1 |= SC1_BLUEMANA;
		if (ent->v.greenmana != host_cl->old_v.greenmana)
			sc1 |= SC1_GREENMANA;
		if (ent->v.experience != host_cl->old_v.experience)
			sc1 |= SC1_EXPERIENCE;
		if (ent->v.cnt_torch != host_cl->old_v.cnt_torch)
			sc1 |= SC1_CNT_TORCH;
		if (ent->v.cnt_h_boost != host_cl->old_v.cnt_h_boost)
			sc1 |= SC1_CNT_H_BOOST;
		if (ent->v.cnt_sh_boost != host_cl->old_v.cnt_sh_boost)
			sc1 |= SC1_CNT_SH_BOOST;
		if (ent->v.cnt_mana_boost != host_cl->old_v.cnt_mana_boost)
			sc1 |= SC1_CNT_MANA_BOOST;
		if (ent->v.cnt_teleport != host_cl->old_v.cnt_teleport)
			sc1 |= SC1_CNT_TELEPORT;
		if (ent->v.cnt_tome != host_cl->old_v.cnt_tome)
			sc1 |= SC1_CNT_TOME;
		if (ent->v.cnt_summon != host_cl->old_v.cnt_summon)
			sc1 |= SC1_CNT_SUMMON;
		if (ent->v.cnt_invisibility != host_cl->old_v.cnt_invisibility)
			sc1 |= SC1_CNT_INVISIBILITY;
		if (ent->v.cnt_glyph != host_cl->old_v.cnt_glyph)
			sc1 |= SC1_CNT_GLYPH;
		if (ent->v.cnt_haste != host_cl->old_v.cnt_haste)
			sc1 |= SC1_CNT_HASTE;
		if (ent->v.cnt_blast != host_cl->old_v.cnt_blast)
			sc1 |= SC1_CNT_BLAST;
		if (ent->v.cnt_polymorph != host_cl->old_v.cnt_polymorph)
			sc1 |= SC1_CNT_POLYMORPH;
		if (ent->v.cnt_flight != host_cl->old_v.cnt_flight)
			sc1 |= SC1_CNT_FLIGHT;
		if (ent->v.cnt_cubeofforce != host_cl->old_v.cnt_cubeofforce)
			sc1 |= SC1_CNT_CUBEOFFORCE;
		if (ent->v.cnt_invincibility != host_cl->old_v.cnt_invincibility)
			sc1 |= SC1_CNT_INVINCIBILITY;
		if (ent->v.artifact_active != host_cl->old_v.artifact_active)
			sc1 |= SC1_ARTIFACT_ACTIVE;
		if (ent->v.artifact_low != host_cl->old_v.artifact_low)
			sc1 |= SC1_ARTIFACT_LOW;
		if (ent->v.movetype != host_cl->old_v.movetype)
			sc1 |= SC1_MOVETYPE;
		if (ent->v.cameramode != host_cl->old_v.cameramode)
			sc1 |= SC1_CAMERAMODE;
		if (ent->v.hasted != host_cl->old_v.hasted)
			sc1 |= SC1_HASTED;
		if (ent->v.inventory != host_cl->old_v.inventory)
			sc1 |= SC1_INVENTORY;
		if (ent->v.rings_active != host_cl->old_v.rings_active)
			sc1 |= SC1_RINGS_ACTIVE;

		if (ent->v.rings_low != host_cl->old_v.rings_low)
			sc2 |= SC2_RINGS_LOW;
		if (ent->v.armor_amulet != host_cl->old_v.armor_amulet)
			sc2 |= SC2_AMULET;
		if (ent->v.armor_bracer != host_cl->old_v.armor_bracer)
			sc2 |= SC2_BRACER;
		if (ent->v.armor_breastplate != host_cl->old_v.armor_breastplate)
			sc2 |= SC2_BREASTPLATE;
		if (ent->v.armor_helmet != host_cl->old_v.armor_helmet)
			sc2 |= SC2_HELMET;
		if (ent->v.ring_flight != host_cl->old_v.ring_flight)
			sc2 |= SC2_FLIGHT_T;
		if (ent->v.ring_water != host_cl->old_v.ring_water)
			sc2 |= SC2_WATER_T;
		if (ent->v.ring_turning != host_cl->old_v.ring_turning)
			sc2 |= SC2_TURNING_T;
		if (ent->v.ring_regeneration != host_cl->old_v.ring_regeneration)
			sc2 |= SC2_REGEN_T;
//		if (ent->v.haste_time != host_cl->old_v.haste_time)
//			sc2 |= SC2_HASTE_T;
//		if (ent->v.tome_time != host_cl->old_v.tome_time)
//			sc2 |= SC2_TOME_T;
		if (ent->v.puzzle_inv1 != host_cl->old_v.puzzle_inv1)
			sc2 |= SC2_PUZZLE1;
		if (ent->v.puzzle_inv2 != host_cl->old_v.puzzle_inv2)
			sc2 |= SC2_PUZZLE2;
		if (ent->v.puzzle_inv3 != host_cl->old_v.puzzle_inv3)
			sc2 |= SC2_PUZZLE3;
		if (ent->v.puzzle_inv4 != host_cl->old_v.puzzle_inv4)
			sc2 |= SC2_PUZZLE4;
		if (ent->v.puzzle_inv5 != host_cl->old_v.puzzle_inv5)
			sc2 |= SC2_PUZZLE5;
		if (ent->v.puzzle_inv6 != host_cl->old_v.puzzle_inv6)
			sc2 |= SC2_PUZZLE6;
		if (ent->v.puzzle_inv7 != host_cl->old_v.puzzle_inv7)
			sc2 |= SC2_PUZZLE7;
		if (ent->v.puzzle_inv8 != host_cl->old_v.puzzle_inv8)
			sc2 |= SC2_PUZZLE8;
		if (ent->v.max_health != host_cl->old_v.max_health)
			sc2 |= SC2_MAXHEALTH;
		if (ent->v.max_mana != host_cl->old_v.max_mana)
			sc2 |= SC2_MAXMANA;
		if (ent->v.flags != host_cl->old_v.flags)
			sc2 |= SC2_FLAGS;
	}

	if (!sc1 && !sc2)
		goto end;

	MSG_WriteByte (msg, svc_update_inv);
	test = 0;
	if (sc1 & 0x000000ff)
		test |= 1;
	if (sc1 & 0x0000ff00)
		test |= 2;
	if (sc1 & 0x00ff0000)
		test |= 4;
	if (sc1 & 0xff000000)
		test |= 8;
	if (sc2 & 0x000000ff)
		test |= 16;
	if (sc2 & 0x0000ff00)
		test |= 32;
	if (sc2 & 0x00ff0000)
		test |= 64;
	if (sc2 & 0xff000000)
		test |= 128;

	MSG_WriteByte (msg, test);

	if (test & 1)
		MSG_WriteByte (msg, sc1 & 0xff);
	if (test & 2)
		MSG_WriteByte (msg, (sc1 >> 8) & 0xff);
	if (test & 4)
		MSG_WriteByte (msg, (sc1 >> 16) & 0xff);
	if (test & 8)
		MSG_WriteByte (msg, (sc1 >> 24) & 0xff);
	if (test & 16)
		MSG_WriteByte (msg, sc2 & 0xff);
	if (test & 32)
		MSG_WriteByte (msg, (sc2 >> 8) & 0xff);
	if (test & 64)
		MSG_WriteByte (msg, (sc2 >> 16) & 0xff);
	if (test & 128)
		MSG_WriteByte (msg, (sc2 >> 24) & 0xff);

	if (sc1 & SC1_HEALTH)
		MSG_WriteShort (msg, ent->v.health);
	if (sc1 & SC1_LEVEL)
		MSG_WriteByte(msg, ent->v.level);
	if (sc1 & SC1_INTELLIGENCE)
		MSG_WriteByte(msg, ent->v.intelligence);
	if (sc1 & SC1_WISDOM)
		MSG_WriteByte(msg, ent->v.wisdom);
	if (sc1 & SC1_STRENGTH)
		MSG_WriteByte(msg, ent->v.strength);
	if (sc1 & SC1_DEXTERITY)
		MSG_WriteByte(msg, ent->v.dexterity);
//	if (sc1 & SC1_WEAPON)
//		MSG_WriteByte (msg, ent->v.weapon);
	if (sc1 & SC1_BLUEMANA)
		MSG_WriteByte (msg, ent->v.bluemana);
	if (sc1 & SC1_GREENMANA)
		MSG_WriteByte (msg, ent->v.greenmana);
	if (sc1 & SC1_EXPERIENCE)
		MSG_WriteLong (msg, ent->v.experience);
	if (sc1 & SC1_CNT_TORCH)
		MSG_WriteByte (msg, ent->v.cnt_torch);
	if (sc1 & SC1_CNT_H_BOOST)
		MSG_WriteByte (msg, ent->v.cnt_h_boost);
	if (sc1 & SC1_CNT_SH_BOOST)
		MSG_WriteByte (msg, ent->v.cnt_sh_boost);
	if (sc1 & SC1_CNT_MANA_BOOST)
		MSG_WriteByte (msg, ent->v.cnt_mana_boost);
	if (sc1 & SC1_CNT_TELEPORT)
		MSG_WriteByte (msg, ent->v.cnt_teleport);
	if (sc1 & SC1_CNT_TOME)
		MSG_WriteByte (msg, ent->v.cnt_tome);
	if (sc1 & SC1_CNT_SUMMON)
		MSG_WriteByte (msg, ent->v.cnt_summon);
	if (sc1 & SC1_CNT_INVISIBILITY)
		MSG_WriteByte (msg, ent->v.cnt_invisibility);
	if (sc1 & SC1_CNT_GLYPH)
		MSG_WriteByte (msg, ent->v.cnt_glyph);
	if (sc1 & SC1_CNT_HASTE)
		MSG_WriteByte (msg, ent->v.cnt_haste);
	if (sc1 & SC1_CNT_BLAST)
		MSG_WriteByte (msg, ent->v.cnt_blast);
	if (sc1 & SC1_CNT_POLYMORPH)
		MSG_WriteByte (msg, ent->v.cnt_polymorph);
	if (sc1 & SC1_CNT_FLIGHT)
		MSG_WriteByte (msg, ent->v.cnt_flight);
	if (sc1 & SC1_CNT_CUBEOFFORCE)
		MSG_WriteByte (msg, ent->v.cnt_cubeofforce);
	if (sc1 & SC1_CNT_INVINCIBILITY)
		MSG_WriteByte (msg, ent->v.cnt_invincibility);
	if (sc1 & SC1_ARTIFACT_ACTIVE)
		MSG_WriteByte (msg, ent->v.artifact_active);
	if (sc1 & SC1_ARTIFACT_LOW)
		MSG_WriteByte (msg, ent->v.artifact_low);
	if (sc1 & SC1_MOVETYPE)
		MSG_WriteByte (msg, ent->v.movetype);
	if (sc1 & SC1_CAMERAMODE)
		MSG_WriteByte (msg, ent->v.cameramode);
	if (sc1 & SC1_HASTED)
		MSG_WriteFloat (msg, ent->v.hasted);
	if (sc1 & SC1_INVENTORY)
		MSG_WriteByte (msg, ent->v.inventory);
	if (sc1 & SC1_RINGS_ACTIVE)
		MSG_WriteByte (msg, ent->v.rings_active);

	if (sc2 & SC2_RINGS_LOW)
		MSG_WriteByte (msg, ent->v.rings_low);
	if (sc2 & SC2_AMULET)
		MSG_WriteByte(msg, ent->v.armor_amulet);
	if (sc2 & SC2_BRACER)
		MSG_WriteByte(msg, ent->v.armor_bracer);
	if (sc2 & SC2_BREASTPLATE)
		MSG_WriteByte(msg, ent->v.armor_breastplate);
	if (sc2 & SC2_HELMET)
		MSG_WriteByte(msg, ent->v.armor_helmet);
	if (sc2 & SC2_FLIGHT_T)
		MSG_WriteByte(msg, ent->v.ring_flight);
	if (sc2 & SC2_WATER_T)
		MSG_WriteByte(msg, ent->v.ring_water);
	if (sc2 & SC2_TURNING_T)
		MSG_WriteByte(msg, ent->v.ring_turning);
	if (sc2 & SC2_REGEN_T)
		MSG_WriteByte(msg, ent->v.ring_regeneration);
//	if (sc2 & SC2_HASTE_T)
//		MSG_WriteFloat(msg, ent->v.haste_time);
//	if (sc2 & SC2_TOME_T)
//		MSG_WriteFloat(msg, ent->v.tome_time);
	if (sc2 & SC2_PUZZLE1)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv1));
	if (sc2 & SC2_PUZZLE2)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv2));
	if (sc2 & SC2_PUZZLE3)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv3));
	if (sc2 & SC2_PUZZLE4)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv4));
	if (sc2 & SC2_PUZZLE5)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv5));
	if (sc2 & SC2_PUZZLE6)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv6));
	if (sc2 & SC2_PUZZLE7)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv7));
	if (sc2 & SC2_PUZZLE8)
		MSG_WriteString(msg, PR_GetString(ent->v.puzzle_inv8));
	if (sc2 & SC2_MAXHEALTH)
		MSG_WriteShort(msg, ent->v.max_health);
	if (sc2 & SC2_MAXMANA)
		MSG_WriteByte(msg, ent->v.max_mana);
	if (sc2 & SC2_FLAGS)
		MSG_WriteFloat(msg, ent->v.flags);

end:
	memcpy (&host_cl->old_v, &ent->v, sizeof(host_cl->old_v));
}
