/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Private ABI for the effect adapters, matching sv_effect_init.rs.  Keep
 * parse and send failures distinct even when a parse ends in a send.
 */
#ifndef SV_EFFECT_TARGET_H
#define SV_EFFECT_TARGET_H

/* wire::Runtime holds addresses, not snapshots of mutable server state. */
typedef struct {
	byte		*effects;
	size_t		effect_size;
	double		*time;
	float		**globals;
	float		*ce_scale;
	size_t		edict_origin;
	int		start_effect;
} sv_effect_runtime_t;

#define SV_EFFECT_RUNTIME { \
	(byte *) sv.Effects, sizeof (struct EffectT), &sv.time, &pr_globals, \
	&sv_ce_scale.value, offsetof (edict_t, v.origin), svc_start_effect \
}

_Static_assert (sizeof (((struct EffectT *) 0)->type) == sizeof (int) &&
		sizeof (((struct EffectT *) 0)->expire_time) == sizeof (float),
		"effect slot header");
_Static_assert (sizeof (vec3_t) == 3 * sizeof (float), "vectors");

/* Same fields, different EffectT layouts. Keep this order in wire::Fields. */
typedef struct {
	size_t	kind, expire_time;
	size_t	rain_min_org, rain_max_org, rain_e_size, rain_dir;
	size_t	rain_next_time, rain_wait, rain_color, rain_count;
	size_t	fountain_pos, fountain_angle, fountain_movedir;
	size_t	fountain_color, fountain_cnt;
	size_t	quake_origin, quake_radius;
	size_t	smoke_origin, smoke_velocity, smoke_framelength, smoke_frame;
	size_t	flash_origin, rd_origin;
	size_t	teleporter_origin, teleporter_velocity, teleporter_skinnum;
	size_t	missile_origin, missile_velocity, missile_angle, missile_avelocity;
} sv_effect_fields_t;

#define EF(member)	offsetof (struct EffectT, member)
/* The original sender reads Flash through Smoke, unlike QC and savegames. */
_Static_assert (EF(ef.Flash.origin) == EF(ef.Smoke.origin), "flash wire origin");

#define SV_EFFECT_FIELDS { \
	EF(type), EF(expire_time), \
	EF(ef.Rain.min_org), EF(ef.Rain.max_org), EF(ef.Rain.e_size), EF(ef.Rain.dir), \
	EF(ef.Rain.next_time), EF(ef.Rain.wait), EF(ef.Rain.color), EF(ef.Rain.count), \
	EF(ef.Fountain.pos), EF(ef.Fountain.angle), EF(ef.Fountain.movedir), \
	EF(ef.Fountain.color), EF(ef.Fountain.cnt), \
	EF(ef.Quake.origin), EF(ef.Quake.radius), \
	EF(ef.Smoke.origin), EF(ef.Smoke.velocity), EF(ef.Smoke.framelength), EF(ef.Smoke.frame), \
	EF(ef.Flash.origin), EF(ef.RD.origin), \
	EF(ef.Teleporter.origin), EF(ef.Teleporter.velocity), EF(ef.Teleporter.skinnum), \
	EF(ef.Missile.origin), EF(ef.Missile.velocity), EF(ef.Missile.angle), EF(ef.Missile.avelocity), \
}

_Static_assert (OFS_RETURN == 1 && OFS_PARM0 == 4 && OFS_PARM1 == 7 && OFS_PARM2 == 10 &&
		OFS_PARM3 == 13 && OFS_PARM4 == 16 && OFS_PARM5 == 19 && OFS_PARM6 == 22 &&
		OFS_PARM7 == 25, "QuakeC parameter offsets");

/* Shared by sv_effect_wire.rs and sv_effect_kinds.rs on both servers. */
_Static_assert (MAX_EFFECTS == 256, "effect slots fit the byte index on the wire");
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

typedef enum {
	SV_EFFECT_OK,
	SV_EFFECT_FULL,
	SV_EFFECT_BAD_PARSE,
	SV_EFFECT_BAD_SEND,
	SV_EFFECT_BAD_MULTI
} sv_effect_status_t;

/* sv_effect_save.rs: a failed load leaves fclose to the adapter. A save
 * never closes the stream, including after writing a bad slot's header. */
typedef enum {
	SV_EFFECT_FILE_OK,
	SV_EFFECT_BAD_TYPE,
	SV_EFFECT_MISSING_COUNT,
	SV_EFFECT_BAD_COUNT,
	SV_EFFECT_MISSING_INDEX,
	SV_EFFECT_BAD_INDEX,
	SV_EFFECT_MALFORMED,
#ifndef H2W
	SV_EFFECT_MISSING_STYLE,
	SV_EFFECT_EARLY_HEADER,
#endif
} sv_effect_file_status_t;

typedef struct {
	sv_effect_file_status_t status;
	int index;
} sv_effect_file_result_t;

sv_effect_file_result_t SvEffect_Save (FILE *fh);
sv_effect_file_result_t SvEffect_Load (FILE *fh);
sv_effect_status_t SvEffect_Parse (sizebuf_t *sb);
#ifdef H2W
#ifdef VM_CALLBACKS
int SV_TrySendEffect (sizebuf_t *sb, int idx);
#endif
sv_effect_status_t SvEffect_Send (sizebuf_t *sb, int idx);
sv_effect_status_t SvEffect_ParseMulti (sizebuf_t *sb);
#else
sv_effect_file_result_t SvEffect_LoadLightstyles (FILE *fh, char str[32768]);
sv_effect_status_t SvEffect_Update (sizebuf_t *sb);
#endif

static inline const char *SvEffect_Diagnostic (sv_effect_status_t status)
{
	switch (status)
	{
	case SV_EFFECT_OK:
		return NULL;
	case SV_EFFECT_FULL:
		return "MAX_EFFECTS reached";
	case SV_EFFECT_BAD_PARSE:
		return "SV_ParseEffect: bad type";
	case SV_EFFECT_BAD_SEND:
		return "SV_SendEffect: bad type";
	case SV_EFFECT_BAD_MULTI:
		return "SV_ParseMultiEffect: bad type";
	}
	return NULL;
}

/* Only the C caller delivers the QC diagnostic, after the effect code has
 * returned. Do not substitute Host_Error: PR_RunError records VM history. */
static inline void SvEffect_Finish (sv_effect_status_t status)
{
	const char *message = SvEffect_Diagnostic (status);
	if (message)
		PR_RunError ("%s", message);
}

#endif
