/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native renderer and host boundary for persistent client effects.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "cl_muzzle.h"
extern unsigned int hw_effect_seed;
extern entity_t EffectEntities[256];
extern unsigned int cl_effect_used[256 / 32];

/* Demo rewind (cl_demo.c, GitHub #76).  cl.Effects and its active bits ride
 * in the cl snapshot; the entities they index and the HW RNG are here. */
const demo_region_t CL_Effects_Regions[] = {
	DEMO_REGION(EffectEntities),
	DEMO_REGION(cl_effect_used),
	DEMO_REGION(hw_effect_seed),
};

extern entity_t *CL_NewRavenPower (int idx, const vec3_t origin, const vec3_t velocity, byte *map);
extern void CL_FreeEffect (int idx);

extern int CL_ReadEffect (int override_type, int hw, int protocol, int js, float *skin);
extern int CL_InitEffect (int idx, int hw, float skin, byte *map);

void CL_PuffVelocity (int i, vec3_t velocity)
{
	float s, c;
	q_sincosdeg (i * 45, &s, &c);
	velocity[0] = 10 * c;
	velocity[1] = 10 * s;
	velocity[2] = 0;
}

static void CL_ParseEffectInternal (int override_type, qboolean hexenworld)
{
	float skin = 0;
	int result, idx = CL_ReadEffect (override_type, hexenworld, cl_protocol,
	                                 H2_JSProtocol19 (cl_protocol), &skin);
	if (idx < 0)
		return;
	result = CL_InitEffect (idx, hexenworld, skin, vid.colormap);
	if (result < 0)
		Host_Error ("%s: bad type", __thisfunc__);
	if (!result)
		CL_FreeEffect (idx);
	else if (hexenworld)
		CL_Muzzle_NewHWEffect (idx);
	else if (cl.Effects[idx].type == CE_BONESHARD)
		CL_Muzzle_NewEffect (idx, &EffectEntities[cl.Effects[idx].ef.Missile.entity_index]);
}

void CL_ParseEffect (void)
{
	CL_ParseEffectInternal (-1, false);
}

void CL_ParseHWEffect (int type)
{
	CL_ParseEffectInternal (type, true);
}

void CL_EndHWEffect (int idx)
{
	entity_t *ent;

	if (idx < 0 || idx >= MAX_EFFECTS)
		return;
	if (cl.Effects[idx].type == CE_HW_RAVENPOWER ||
			cl.Effects[idx].type == CE_HW_RAVENSTAFF)
	{
		ent = &EffectEntities[cl.Effects[idx].ef.Missile.entity_index];
		R_ParticleExplosion (ent->origin);
	}
	CL_FreeEffect (idx);
}

void CL_MultiHWEffect (const vec3_t origin, const vec3_t velocity,
		const int slots[3])
{
	entity_t *ent;
	int i;

	for (i = 0; i < 3; ++i)
	{
		ent = CL_NewRavenPower (slots[i], origin, velocity, vid.colormap);
		if (ent)
			ent->model = Mod_ForName ("models/ravproj.mdl", true);
	}
	R_ParticleExplosion ((vec3_t) {origin[0], origin[1], origin[2]});
}

extern void CL_RunEffects (float dt, int glows);

void CL_UpdateEffects (void)
{
	float frametime = host_frametime;
	if (cls.state != ca_disconnected && frametime > 0)
		CL_RunEffects (frametime, gl_missile_glows.integer);
}

/* While the projectile slides, trail the drawn missile, not its real origin. */
void CL_EffectTrail (int type, entity_t *ent, vec3_t org)
{
	vec3_t org2;
	VectorCopy (ent->origin, org2);
	if (CL_Muzzle_EffectTrail (ent, org, org2) >= 0)
	{
		if (type == CE_HW_DRILLA)
			R_RocketTrail (org, org2, rt_setstaff);
		else
			R_RunParticleEffect4 (org2, 10, 368 + rand() % 16, pt_slowgrav, 3);
	}
}

/* Preserve the native argument evaluation order of the two random draws. */
void CL_SheepParticles (vec3_t origin)
{
	R_RunParticleEffect4 (origin, 7, 144 + rand() % 15, pt_explode2, 1 + rand() % 5);
}
