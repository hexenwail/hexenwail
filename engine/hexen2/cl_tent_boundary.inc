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
#define MAX_STREAMS			32
#define MAX_STREAM_ENTITIES		128
#define STREAM_ATTACHED			16
typedef struct
{
	int	type;
	int	entity;
	int	tag;
	int	flags;
	int	skin;
	struct qmodel_s *models[4];
	vec3_t	source;
	vec3_t	dest;
	vec3_t	offset;
	float	endTime;
	float	lastTrailTime;
	qboolean fixed_dest;	/* CL_CreateStream: never re-aimed by cl_truelightning */
} stream_t;
extern stream_t *CL_ReserveEffectStream (int effect, int tag, double now);
extern int CL_InstallStream (int type, int ent, int flags, int tag, float duration,
        int skin, qmodel_t *const models[4], const vec3_t source, const vec3_t dest,
        const vec3_t origin, double now, int fixed);
extern void CL_DrawStreams (byte *colormap, float aim);
_Static_assert (sizeof(stream_t) == (sizeof(void *) == 8 ? 104 : 84) &&
                offsetof(stream_t, source) == (sizeof(void *) == 8 ? 56 : 36), "Rust stream ABI");
extern stream_t cl_Streams[MAX_STREAMS];
extern entity_t StreamEntities[MAX_STREAM_ENTITIES];
extern int StreamEntityCount;
/* Demo rewind (cl_demo.c, GitHub #76): streams are client state a message
 * creates and later frames advance, so a keyframe carries them. */
const demo_region_t CL_TEnts_Regions[] = {
	DEMO_REGION(cl_Streams),
	DEMO_REGION(StreamEntities),
	DEMO_REGION(StreamEntityCount),
};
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
extern cvar_t cl_truelightning;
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
		/* Consume both endpoints before rejecting a signed entity number. */
		if (e.entity < 0 || e.entity >= MAX_EDICTS)
		{
			Con_DPrintf ("ParseStream: entity %d out of range\n", e.entity);
			return;
		}
		for (int i = 0; i < 4; i++)
			if (e.models[i])
				models[i] = Mod_ForName (e.models[i], true);
		if (!models[0])
			Sys_Error ("ParseStream: bad type");
		if (CL_InstallStream (e.kind, e.entity, e.flags, e.flags & 15, e.duration, e.skin, models,
		                      e.pos, e.dest, cl_entities[e.entity].origin, cl.time, false) < 0)
			Con_Printf ("stream list overflow\n");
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

/* A stream built by the caller rather than read off the wire: HexenWorld's
 * temp entities (cl_hw_tent_fx.inc) make ice storms, hammer and chain
 * lightning, sunstaff beams and cube beams this way, as the original HW
 * client's CreateStream did.  The caller supplies the models, so a missing
 * one costs this stream and never reaches Sys_Error; a model slot the
 * renderer below will draw must be filled, or the stream is refused.
 * fixed_dest is set because these endpoints are the effect's own geometry:
 * cl_truelightning re-aiming a lightning-hammer bolt at the crosshair would
 * be wrong.  attach_origin, for STREAM_ATTACHED, is where the caller has
 * just resolved ent to be: cl_entities[ent] is not updated until
 * CL_RelinkEntities, so for an entity new in this very packet it still
 * holds zero or a stale position, and the offset taken from it would throw
 * the beam's start across the map.  NULL falls back to cl_entities, as
 * the network reader does.  Returns false when nothing was created. */
qboolean CL_CreateStream (int type, int ent, int flags, int tag, float duration,
		int skin, qmodel_t *const models[4],
		const vec3_t source, const vec3_t dest, const vec3_t attach_origin)
{
	int result;

	if (ent < 0 || ent >= MAX_EDICTS)
		return false;
	result = CL_InstallStream (type, ent, flags, tag, duration, skin, models,
	                           source, dest, attach_origin ? attach_origin : cl_entities[ent].origin,
	                           cl.time, true);
	if (result < 0)
		Con_Printf ("stream list overflow\n");
	return result > 0;
}

void CL_CreateEffectStream (int effect, int tag,
		const vec3_t source, const vec3_t dest)
{
	stream_t *stream;

	stream = CL_ReserveEffectStream (effect, tag, cl.time);
	if (!stream)
		return;
	stream->models[0] = Mod_ForName ("models/stchain.mdl", true);
	stream->endTime = cl.time + 0.1;
	VectorCopy (source, stream->source);
	VectorCopy (dest, stream->dest);
}

void CL_UpdateTEnts(void)
{
	/* Report the previous pass even if it stopped on a full entity list. */
	dev_stats.streams = StreamEntityCount;
	CL_DrawStreams (vid.colormap, cl_truelightning.value);
}
