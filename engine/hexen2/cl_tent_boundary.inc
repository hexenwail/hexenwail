/*
 * Native renderer, sound and model calls for Rust temporary effects.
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
#include "quake_sound.h"
#define STREAM_ATTACHED			16
/* Quake's copy of sound/<name> under its private name, or NULL when no
 * Quake PAK is mounted or neither game has the file (hknight/hit.wav is
 * not in the shareware PAK). */
static sfx_t *CL_PrecacheQuakeTEntSound (const char *name)
{
	char	path[MAX_QPATH], quake[MAX_QPATH];

	if (FS_QuakeMode () == FS_QUAKE_NONE)
		return NULL;
	q_snprintf (path, sizeof(path), "sound/%s", name);
	if (!FS_FileExists (path, NULL))
		return NULL;
	q_snprintf (quake, sizeof(quake), "%s%s", QUAKE_SOUND_PREFIX, name);
	return S_PrecacheSound (quake);
}
extern sfx_t *cl_tent_sounds[12];
extern const char *CL_TEntSample (size_t index);
extern sfx_t *CL_TEntSound (int kind, int quake);

/* Rebuild on every S_ClearPrecache, including absent private samples. */
void CL_PrecacheTEntSounds (void)
{
	for (size_t i = 0; i < sizeof(cl_tent_sounds) / sizeof(cl_tent_sounds[0]); i++)
	{
		const char *name = CL_TEntSample (i);
		cl_tent_sounds[i] = i < 7 ? CL_PrecacheQuakeTEntSound (name) : S_PrecacheSound (name);
	}
}

struct tent_effect {
	const char *models[4], *script;
	vec3_t pos, dest;
	int kind, quake, entity, flags, skin;
	float duration;
	int color, count;
};
extern int CL_DecodeTEnt (int wire, struct tent_effect *effect);
extern int CL_TryWireStream (const struct tent_effect *effect);
enum tent_action {
	TENT_SKIP, TENT_IMPACT, TENT_BLAST, TENT_BLOB, TENT_BEAM,
	TENT_STREAM, TENT_LAVA, TENT_TELEPORT, TENT_PULSE, TENT_UNKNOWN
};

void CL_ParseTEnt(void)
{
	CL_ParseTEntType (MSG_ReadByte());
}

void CL_ParseTEntType(int type)
{
	struct tent_effect e;
	dlight_t *dl;
	sfx_t *sound;
	qmodel_t *models[4] = {NULL};
	switch (CL_DecodeTEnt (type, &e))
	{
	case TENT_SKIP:
		return;
	case TENT_IMPACT:
#ifdef GLQUAKE
		R_AddDecal (e.pos, DECAL_IMPACT);
#endif
		if (!r_partscript_live || !R_PartScript_Effect (e.script, e.pos, NULL, 1, -1))
			R_RunParticleEffect (e.pos, vec3_origin, e.color, e.count);
		break;
	case TENT_BLOB:
		R_BlobExplosion (e.pos);
		break;
	case TENT_BLAST:
#ifdef GLQUAKE
		R_AddDecal (e.pos, DECAL_SCORCH);
#endif
		R_ParticleExplosion (e.pos);
		dl = CL_AllocDlight (0);
		VectorCopy (e.pos, dl->origin);
		dl->radius = 350;
		dl->die = cl.time + 0.5;
		dl->decay = 300;
		// Make the dynamic light red
		dl->color[0] = 0.8;
		dl->color[1] = 0.2;
		dl->color[2] = 0.2;
		dl->color[3] = 0.7;
		break;
	case TENT_BEAM:
		for (int i = 1; i < MAX_MODELS; i++)
			if (cl.model_precache[i] && !strcmp(cl.model_precache[i]->name, e.models[0]))
			{
				models[0] = cl.model_precache[i];
				break;
			}
		CL_CreateStream (e.kind, e.entity, e.entity == cl.viewentity ? STREAM_ATTACHED : 0,
		                 0, 0.2, 0, models, e.pos, e.dest, NULL);
		return;
	case TENT_STREAM:
		Host_Propagate (CL_TryWireStream (&e));
		return;
	case TENT_LAVA:
		R_LavaSplash (e.pos);
		return;
	case TENT_TELEPORT:
		R_TeleportSplash (e.pos);
		return;
	case TENT_PULSE:
	{
		int entidx = e.entity;
		entity_t *tent;
		if (entidx < 0 || entidx >= MAX_EDICTS)
			return;		/* off the wire, signed: never index with it */
		tent = &cl_entities[entidx];
		dl = CL_AllocDlight(0);
		VectorCopy(tent->origin, dl->origin);
		dl->radius = 250;
		dl->die = cl.time + 0.5;
		dl->decay = 300;
		if (tent->model)
		{
			float *gs;
			R_GetPimpFlags(tent, &gs);
			dl->color[0] = gs[COLOR_R];
			dl->color[1] = gs[COLOR_G];
			dl->color[2] = gs[COLOR_B];
			dl->color[3] = gs[COLOR_A];
		}
		return;
	}
	default:
		Con_DPrintf ("%s: Unknown effect type %d, skipping\n", __thisfunc__, type);
		return;
	}
	sound = CL_TEntSound (e.kind, e.quake);
	if (sound)
		S_StartSound (-1, 0, sound, e.pos, 1, 1);
}
