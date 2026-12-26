/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Hexen II's storage, layouts, constants and QC error delivery for
 * sv_effect_h2.rs (#1152), the port of engine/hexen2/sv_effect.c.
 * CMake compiles it into the targets that link the sv_effect_h2 feature,
 * hexenwail (with the web build) and h2ded.  HexenWorld's server has its own,
 * sv_effect_hw.rs (#1153).
 */
#include "quakedef.h"
#include "sv_effect_target.h"

void SV_ParseEffect (sizebuf_t *sb)
{
	SvEffect_Finish (SvEffect_Parse (sb));
}

void SV_UpdateEffects (sizebuf_t *sb)
{
	SvEffect_Finish (SvEffect_Update (sb));
}

void SV_SaveEffects (FILE *fh)
{
	if (SvEffect_Save (fh).status != SV_EFFECT_FILE_OK)
		Host_Error ("%s: bad type", "SV_SaveEffects");
}

void SV_LoadLightstyles (FILE *fh, char str[32768])
{
	sv_effect_file_result_t result = SvEffect_LoadLightstyles (fh, str);
	if (result.status == SV_EFFECT_FILE_OK)
		return;
	fclose (fh);
	if (result.status == SV_EFFECT_MISSING_STYLE)
		Host_Error ("Truncated savefile: missing light style %d", result.index);
	Host_Error ("Incompatible version-5 save: %d light styles, expected %d%s",
		    result.index, MAX_LIGHTSTYLES, result.index == 64 ? " (jsHexen2 layout)" : "");
}

void SV_LoadEffects (FILE *fh)
{
	sv_effect_file_result_t result = SvEffect_Load (fh);
	if (result.status == SV_EFFECT_FILE_OK)
		return;
	fclose (fh);
	switch (result.status)
	{
	case SV_EFFECT_MISSING_COUNT:
	case SV_EFFECT_BAD_COUNT:
		Host_Error ("%s: missing or invalid effect count", "SV_LoadEffects");
	case SV_EFFECT_MISSING_INDEX:
	case SV_EFFECT_BAD_INDEX:
		Host_Error ("%s: bad index", "SV_LoadEffects");
	case SV_EFFECT_BAD_TYPE:
		Host_Error ("%s: bad type", "SV_LoadEffects");
	default:
		Host_Error ("%s: truncated or malformed effect %d", "SV_LoadEffects", result.index);
	}
}

_Static_assert (sizeof (qboolean) == sizeof (int), "qboolean is an int");
_Static_assert (sizeof (((struct EffectT *) 0)->ef.Chunk.type) == 1 &&
		sizeof (((struct EffectT *) 0)->ef.Chunk.numChunks) == 1,
		"the chunk's type and count are bytes");

#define EF(member)	offsetof (struct EffectT, member)

/* sv_effect_h2.rs's TargetFacts, field for field. */
typedef struct {
	byte		*effects;
	size_t		effect_size;
	int		max_effects, max_lightstyles;
	size_t		e_type, e_expire_time;
	size_t		rain_min_org, rain_max_org, rain_e_size, rain_dir, rain_next_time;
	size_t		rain_wait, rain_color, rain_count, rain_flags;
	size_t		fountain_pos, fountain_angle, fountain_movedir, fountain_color, fountain_cnt;
	size_t		quake_origin, quake_radius;
	size_t		smoke_origin, smoke_velocity, smoke_framelength, smoke_frame;
	size_t		flash_origin;
	size_t		rd_origin, rd_color, rd_lifetime;
	size_t		tele_origin, tele_velocity, tele_skinnum;
	size_t		missile_origin, missile_velocity, missile_angle, missile_avelocity;
	size_t		chunk_origin, chunk_type, chunk_src_vel, chunk_num_chunks;
	sizebuf_t	*reliable_datagram;
	double		*time;
	const char	**lightstyles;
	int		*maxclients;
	struct client_s	**clients;
	size_t		client_size, client_active, client_datagram, client_edict;
	size_t		edict_origin;
	int		*protocol;
	qboolean	*js_protocol19;
	float		**pr_globals;
	float		*ce_scale, *ce_max_size;
	int		ofs_return, ofs_parm[8];
	int		msg_start_effect, raven_111, raven_112;
} sv_effect_h2_facts_t;

extern cvar_t	sv_ce_scale, sv_ce_max_size;

const sv_effect_h2_facts_t SvEffectH2_TargetFacts = {
	(byte *) sv.Effects, sizeof (struct EffectT), MAX_EFFECTS, MAX_LIGHTSTYLES,
	EF(type), EF(expire_time),
	EF(ef.Rain.min_org), EF(ef.Rain.max_org), EF(ef.Rain.e_size), EF(ef.Rain.dir),
	EF(ef.Rain.next_time), EF(ef.Rain.wait), EF(ef.Rain.color), EF(ef.Rain.count),
	EF(ef.Rain.flags),
	EF(ef.Fountain.pos), EF(ef.Fountain.angle), EF(ef.Fountain.movedir),
	EF(ef.Fountain.color), EF(ef.Fountain.cnt),
	EF(ef.Quake.origin), EF(ef.Quake.radius),
	EF(ef.Smoke.origin), EF(ef.Smoke.velocity), EF(ef.Smoke.framelength), EF(ef.Smoke.frame),
	EF(ef.Flash.origin),
	EF(ef.RD.origin), EF(ef.RD.color), EF(ef.RD.lifetime),
	EF(ef.Teleporter.origin), EF(ef.Teleporter.velocity), EF(ef.Teleporter.skinnum),
	EF(ef.Missile.origin), EF(ef.Missile.velocity), EF(ef.Missile.angle),
	EF(ef.Missile.avelocity),
	EF(ef.Chunk.origin), EF(ef.Chunk.type), EF(ef.Chunk.srcVel), EF(ef.Chunk.numChunks),
	&sv.reliable_datagram, &sv.time, sv.lightstyles,
	&svs.maxclients, &svs.clients,
	sizeof (client_t), offsetof (client_t, active), offsetof (client_t, datagram),
	offsetof (client_t, edict),
	offsetof (edict_t, v.origin),
	&sv_protocol, &svs.js_protocol19,
	&pr_globals,
	&sv_ce_scale.value, &sv_ce_max_size.value,
	OFS_RETURN,
	{ OFS_PARM0, OFS_PARM1, OFS_PARM2, OFS_PARM3, OFS_PARM4, OFS_PARM5, OFS_PARM6, OFS_PARM7 },
	svc_start_effect, PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112
};

size_t SvEffectH2_TargetFactsSize (void)
{
	return sizeof (SvEffectH2_TargetFacts);
}
