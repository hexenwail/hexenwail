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

_Static_assert (CE_FLAMESTREAM == 42 && CE_SNOW == 43 && CE_GRAVITYWELL == 44 &&
		CE_BLDRN_EXPL == 45 && CE_ACID_MUZZFL == 46 && CE_ACID_HIT == 47 &&
		CE_FIREWALL_SMALL == 48 && CE_FIREWALL_MEDIUM == 49 && CE_FIREWALL_LARGE == 50 &&
		CE_LBALL_EXPL == 51 && CE_ACID_SPLAT == 52 && CE_ACID_EXPL == 53 && CE_FBOOM == 54 &&
		CE_CHUNK == 55 && CE_BOMB == 56 && CE_BRN_BOUNCE == 57 && CE_LSHOCK == 58 &&
		CE_FLAMEWALL == 59 && CE_FLAMEWALL2 == 60 && CE_FLOOR_EXPLOSION3 == 61 &&
		CE_ONFIRE == 62, "mission pack effect numbers");

_Static_assert (sizeof (qboolean) == sizeof (int), "qboolean is an int");
_Static_assert (sizeof (((struct EffectT *) 0)->ef.Chunk.type) == 1 &&
		sizeof (((struct EffectT *) 0)->ef.Chunk.numChunks) == 1,
		"the chunk's type and count are bytes");

/* sv_effect_h2.rs's TargetFacts, field for field. */
typedef struct {
	sv_effect_runtime_t runtime;
	int		max_lightstyles;
	sv_effect_fields_t fields;
	size_t		rain_flags, rd_color, rd_lifetime;
	size_t		chunk_origin, chunk_type, chunk_src_vel, chunk_num_chunks;
	sizebuf_t	*reliable_datagram;
	const char	**lightstyles;
	int		*maxclients;
	struct client_s	**clients;
	size_t		client_size, client_active, client_datagram, client_edict;
	int		*protocol;
	qboolean	*js_protocol19;
	float		*ce_max_size;
	int		raven_111, raven_112;
} sv_effect_h2_facts_t;

extern cvar_t	sv_ce_scale, sv_ce_max_size;

const sv_effect_h2_facts_t SvEffectH2_TargetFacts = {
	SV_EFFECT_RUNTIME, MAX_LIGHTSTYLES,
	SV_EFFECT_FIELDS,
	EF(ef.Rain.flags), EF(ef.RD.color), EF(ef.RD.lifetime),
	EF(ef.Chunk.origin), EF(ef.Chunk.type), EF(ef.Chunk.srcVel), EF(ef.Chunk.numChunks),
	&sv.reliable_datagram, sv.lightstyles,
	&svs.maxclients, &svs.clients,
	sizeof (client_t), offsetof (client_t, active), offsetof (client_t, datagram),
	offsetof (client_t, edict),
	&sv_protocol, &svs.js_protocol19,
	&sv_ce_max_size.value,
	PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112
};

size_t SvEffectH2_TargetFactsSize (void)
{
	return sizeof (SvEffectH2_TargetFacts);
}
