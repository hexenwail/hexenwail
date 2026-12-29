/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Only the contiguous runs with identical masks and widths in H2 and HW.
 * The callers consume bit 6, mode-specific flags and timers in wire order. */
#ifndef CL_INVENTORY_H
#define CL_INVENTORY_H

static inline void CL_ReadAttributes (unsigned sc1)
{
	if (sc1 & SC1_HEALTH) cl.v.health = MSG_ReadShort ();
	if (sc1 & SC1_LEVEL) cl.v.level = MSG_ReadByte ();
	if (sc1 & SC1_INTELLIGENCE) cl.v.intelligence = MSG_ReadByte ();
	if (sc1 & SC1_WISDOM) cl.v.wisdom = MSG_ReadByte ();
	if (sc1 & SC1_STRENGTH) cl.v.strength = MSG_ReadByte ();
	if (sc1 & SC1_DEXTERITY) cl.v.dexterity = MSG_ReadByte ();
}

static inline void CL_ReadManaAndArtifacts (unsigned sc1, qboolean update_page)
{
	if (sc1 & SC1_BLUEMANA) cl.v.bluemana = MSG_ReadByte ();
	if (sc1 & SC1_GREENMANA) cl.v.greenmana = MSG_ReadByte ();
	if (sc1 & SC1_EXPERIENCE) cl.v.experience = MSG_ReadLong ();

#define READ_COUNT(bit, member, id) do { \
	if (sc1 & (bit)) { \
		cl.v.member = MSG_ReadByte (); \
		if (update_page) INV_UpdateExItem (cl.ex_inventory, id, (int)cl.v.member, false); \
	} \
} while (0)
	READ_COUNT (SC1_CNT_TORCH, cnt_torch, 1);
	READ_COUNT (SC1_CNT_H_BOOST, cnt_h_boost, 2);
	READ_COUNT (SC1_CNT_SH_BOOST, cnt_sh_boost, 3);
	READ_COUNT (SC1_CNT_MANA_BOOST, cnt_mana_boost, 4);
	READ_COUNT (SC1_CNT_TELEPORT, cnt_teleport, 5);
	READ_COUNT (SC1_CNT_TOME, cnt_tome, 6);
	READ_COUNT (SC1_CNT_SUMMON, cnt_summon, 7);
	READ_COUNT (SC1_CNT_INVISIBILITY, cnt_invisibility, 8);
	READ_COUNT (SC1_CNT_GLYPH, cnt_glyph, 9);
	READ_COUNT (SC1_CNT_HASTE, cnt_haste, 10);
	READ_COUNT (SC1_CNT_BLAST, cnt_blast, 11);
	READ_COUNT (SC1_CNT_POLYMORPH, cnt_polymorph, 12);
	READ_COUNT (SC1_CNT_FLIGHT, cnt_flight, 13);
	READ_COUNT (SC1_CNT_CUBEOFFORCE, cnt_cubeofforce, 14);
	READ_COUNT (SC1_CNT_INVINCIBILITY, cnt_invincibility, 15);
#undef READ_COUNT
}

static inline void CL_ReadArmorAndRings (unsigned sc2)
{
	if (sc2 & SC2_AMULET) cl.v.armor_amulet = MSG_ReadByte ();
	if (sc2 & SC2_BRACER) cl.v.armor_bracer = MSG_ReadByte ();
	if (sc2 & SC2_BREASTPLATE) cl.v.armor_breastplate = MSG_ReadByte ();
	if (sc2 & SC2_HELMET) cl.v.armor_helmet = MSG_ReadByte ();
	if (sc2 & SC2_FLIGHT_T) cl.v.ring_flight = MSG_ReadByte ();
	if (sc2 & SC2_WATER_T) cl.v.ring_water = MSG_ReadByte ();
	if (sc2 & SC2_TURNING_T) cl.v.ring_turning = MSG_ReadByte ();
	if (sc2 & SC2_REGEN_T) cl.v.ring_regeneration = MSG_ReadByte ();
}

static inline void CL_ReadLimitsAndFlags (unsigned sc2)
{
	if (sc2 & SC2_MAXHEALTH) cl.v.max_health = MSG_ReadShort ();
	if (sc2 & SC2_MAXMANA) cl.v.max_mana = MSG_ReadByte ();
	if (sc2 & SC2_FLAGS) cl.v.flags = MSG_ReadFloat ();
}

#endif
