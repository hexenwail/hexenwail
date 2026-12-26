/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layouts, addresses, wire constants and QC error delivery
 * for sv_effect_hw.rs (#1153).
 */
#include "quakedef.h"
#include "sv_effect_target.h"

void SV_ParseEffect (sizebuf_t *sb)
{
	SvEffect_Finish (SvEffect_Parse (sb));
}

void SV_SendEffect (sizebuf_t *sb, int idx)
{
	SvEffect_Finish (SvEffect_Send (sb, idx));
}

#ifdef VM_CALLBACKS
void VM_RecordRunError (const char *fmt, ...);

int SV_TrySendEffect (sizebuf_t *sb, int idx)
{
	const char *message = SvEffect_Diagnostic (SvEffect_Send (sb, idx));
	if (!message)
		return 0;
	VM_RecordRunError ("%s", message);
	return 1;
}
#endif

void SV_ParseMultiEffect (sizebuf_t *sb)
{
	SvEffect_Finish (SvEffect_ParseMulti (sb));
}

void SV_SaveEffects (FILE *fh)
{
	if (SvEffect_Save (fh).status != SV_EFFECT_FILE_OK)
		SV_Error ("%s: bad type", "SV_SaveEffects");
}

void SV_LoadEffects (FILE *fh)
{
	sv_effect_file_result_t result = SvEffect_Load (fh);
	if (result.status == SV_EFFECT_FILE_OK)
		return;
	fclose (fh);
	switch (result.status)
	{
	case SV_EFFECT_BAD_COUNT:
		SV_Error ("%s: bad numeffects", "SV_LoadEffects");
	case SV_EFFECT_BAD_INDEX:
		SV_Error ("%s: bad index", "SV_LoadEffects");
	case SV_EFFECT_BAD_TYPE:
		SV_Error ("%s: bad type", "SV_LoadEffects");
	default:
		SV_Error ("Error while loading effects.");
	}
}

extern cvar_t sv_ce_scale;

/* sv_effect_hw.rs matches on these numbers: the effect types are wire values
 * the client switches on, so a change here is a protocol change. */
_Static_assert (CE_RAIN == 1 && CE_FOUNTAIN == 2 && CE_QUAKE == 3 && CE_WHITE_SMOKE == 4 &&
		CE_BLUESPARK == 5 && CE_YELLOWSPARK == 6 && CE_SM_CIRCLE_EXP == 7 &&
		CE_BG_CIRCLE_EXP == 8 && CE_SM_WHITE_FLASH == 9 && CE_WHITE_FLASH == 10 &&
		CE_YELLOWRED_FLASH == 11 && CE_BLUE_FLASH == 12 && CE_SM_BLUE_FLASH == 13 &&
		CE_RED_FLASH == 14 && CE_SM_EXPLOSION == 15 && CE_LG_EXPLOSION == 16 &&
		CE_FLOOR_EXPLOSION == 17 && CE_RIDER_DEATH == 18 && CE_BLUE_EXPLOSION == 19 &&
		CE_GREEN_SMOKE == 20 && CE_GREY_SMOKE == 21 && CE_RED_SMOKE == 22 &&
		CE_SLOW_WHITE_SMOKE == 23 && CE_REDSPARK == 24 && CE_GREENSPARK == 25 &&
		CE_TELESMK1 == 26 && CE_TELESMK2 == 27 && CE_ICEHIT == 28 && CE_MEDUSA_HIT == 29 &&
		CE_MEZZO_REFLECT == 30 && CE_FLOOR_EXPLOSION2 == 31 && CE_XBOW_EXPLOSION == 32 &&
		CE_NEW_EXPLOSION == 33 && CE_MAGIC_MISSILE_EXPLOSION == 34 && CE_GHOST == 35 &&
		CE_BONE_EXPLOSION == 36 && CE_REDCLOUD == 37 && CE_TELEPORTERPUFFS == 38 &&
		CE_TELEPORTERBODY == 39 && CE_BONESHARD == 40 && CE_BONESHRAPNEL == 41,
		"Hexen II effect numbers");
_Static_assert (CE_HWMISSILESTAR == 42 && CE_HWEIDOLONSTAR == 43 && CE_HWSHEEPINATOR == 44 &&
		CE_TRIPMINE == 45 && CE_HWBONEBALL == 46 && CE_HWRAVENSTAFF == 47 &&
		CE_TRIPMINESTILL == 48 && CE_SCARABCHAIN == 49 && CE_SM_EXPLOSION2 == 50 &&
		CE_HWSPLITFLASH == 51 && CE_HWXBOWSHOOT == 52 && CE_HWRAVENPOWER == 53 &&
		CE_HWDRILLA == 54 && CE_DEATHBUBBLES == 55, "HexenWorld effect numbers");
_Static_assert (CE_RIPPLE == 56 && CE_BLDRN_EXPL == 57 && CE_ACID_MUZZFL == 58 && CE_ACID_HIT == 59 &&
		CE_FIREWALL_SMALL == 60 && CE_FIREWALL_MEDIUM == 61 && CE_FIREWALL_LARGE == 62 &&
		CE_LBALL_EXPL == 63 && CE_ACID_SPLAT == 64 && CE_ACID_EXPL == 65 && CE_FBOOM == 66 &&
		CE_BOMB == 67 && CE_BRN_BOUNCE == 68 && CE_LSHOCK == 69 && CE_FLAMEWALL == 70 &&
		CE_FLAMEWALL2 == 71 && CE_FLOOR_EXPLOSION3 == 72 && CE_ONFIRE == 73 &&
		CE_FLAMESTREAM == 74, "mission pack effect numbers");
_Static_assert (OFS_RETURN == 1 && OFS_PARM0 == 4 && OFS_PARM1 == 7 && OFS_PARM2 == 10 &&
		OFS_PARM3 == 13 && OFS_PARM4 == 16 && OFS_PARM5 == 19 && OFS_PARM6 == 22 &&
		OFS_PARM7 == 25, "QuakeC parameter offsets");
_Static_assert (MAX_EFFECTS == 256, "effect slots fit the byte index on the wire");
_Static_assert (sizeof (((struct EffectT *) 0)->type) == sizeof (int) &&
		sizeof (((struct EffectT *) 0)->expire_time) == sizeof (float) &&
		sizeof (((struct EffectT *) 0)->client_list) == sizeof (unsigned int),
		"effect slot header");
_Static_assert (sizeof (vec3_t) == 3 * sizeof (float), "vectors");

#define EF(member)	offsetof (struct EffectT, member)

/* sv_effect_hw.rs's TargetFacts, field for field. */
const struct {
	byte		*effects;
	size_t		effect_size;
	sizebuf_t	*multicast;
	double		*time;
	int		*num_edicts;
	edict_t		**edicts;
	float		**globals;
	float		*ce_scale;
	size_t		origin;
	size_t		type, expire_time, client_list;
	size_t		rain_e_size, rain_dir, rain_min_org, rain_max_org, rain_next_time, rain_wait;
	size_t		rain_color, rain_count;
	size_t		fountain_pos, fountain_angle, fountain_movedir, fountain_color, fountain_cnt;
	size_t		quake_origin, quake_radius;
	size_t		smoke_origin, smoke_velocity, smoke_framelength, smoke_frame;
	size_t		chain_origin, chain_velocity, chain_owner, chain_state, chain_material, chain_tag;
	size_t		flash_origin, rd_origin;
	size_t		teleporter_origin, teleporter_velocity, teleporter_skinnum;
	size_t		missile_angle, missile_origin, missile_avelocity, missile_velocity, missile_speed;
	size_t		xbow_origin, xbow_angle, xbow_vel, xbow_activebolts, xbow_turnedbolts;
	size_t		xbow_bolts, xbow_randseed;
	size_t		bubble_offset, bubble_owner, bubble_count;
	int		max_effects, start_effect, multieffect, pvs_r, all_r;
} SvEffectHw_TargetFacts = {
	(byte *) sv.Effects, sizeof (struct EffectT), &sv.multicast, &sv.time, &sv.num_edicts,
	&sv.edicts, &pr_globals, &sv_ce_scale.value,
	offsetof (edict_t, v.origin),
	EF(type), EF(expire_time), EF(client_list),
	EF(ef.Rain.e_size), EF(ef.Rain.dir), EF(ef.Rain.min_org), EF(ef.Rain.max_org),
	EF(ef.Rain.next_time), EF(ef.Rain.wait), EF(ef.Rain.color), EF(ef.Rain.count),
	EF(ef.Fountain.pos), EF(ef.Fountain.angle), EF(ef.Fountain.movedir), EF(ef.Fountain.color),
	EF(ef.Fountain.cnt),
	EF(ef.Quake.origin), EF(ef.Quake.radius),
	EF(ef.Smoke.origin), EF(ef.Smoke.velocity), EF(ef.Smoke.framelength), EF(ef.Smoke.frame),
	EF(ef.Chain.origin), EF(ef.Chain.velocity), EF(ef.Chain.owner), EF(ef.Chain.state),
	EF(ef.Chain.material), EF(ef.Chain.tag),
	EF(ef.Flash.origin), EF(ef.RD.origin),
	EF(ef.Teleporter.origin), EF(ef.Teleporter.velocity), EF(ef.Teleporter.skinnum),
	EF(ef.Missile.angle), EF(ef.Missile.origin), EF(ef.Missile.avelocity), EF(ef.Missile.velocity),
	EF(ef.Missile.speed),
	EF(ef.Xbow.origin), EF(ef.Xbow.angle), EF(ef.Xbow.vel), EF(ef.Xbow.activebolts),
	EF(ef.Xbow.turnedbolts), EF(ef.Xbow.bolts), EF(ef.Xbow.randseed),
	EF(ef.Bubble.offset), EF(ef.Bubble.owner), EF(ef.Bubble.count),
	MAX_EFFECTS, svc_start_effect, svc_multieffect, MULTICAST_PVS_R, MULTICAST_ALL_R
};
