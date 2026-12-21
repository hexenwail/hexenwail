/*
 * cl_tent.c -- Client side temporary entity effects.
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


// HEADER FILES ------------------------------------------------------------

#include "quakedef.h"
#include "quake_sound.h"
#include "quake_tent.h"

static cvar_t	cl_truelightning = {"cl_truelightning", "1", CVAR_ARCHIVE};

// MACROS ------------------------------------------------------------------

#define MAX_STREAMS			32
#define MAX_STREAM_ENTITIES		128
#define STREAM_ATTACHED			16
#define STREAM_TRANSLUCENT		32

#define	TE_SPIKE			0
#define	TE_SUPERSPIKE			1
#define	TE_GUNSHOT			2
#define	TE_EXPLOSION			3
#define	TE_TAREXPLOSION			4	/* Quake's tarbaby; arrives only as Quake's (#1213) */
#define	TE_LIGHTNING1			5
#define	TE_LIGHTNING2			6
#define	TE_WIZSPIKE			7
#define	TE_KNIGHTSPIKE			8
#define	TE_LIGHTNING3			9
#define	TE_LAVASPLASH			10
#define	TE_TELEPORT			11
//#define TE_EXPLOSION2			12
#define TE_STREAM_CHAIN			25
#define TE_STREAM_SUNSTAFF1		26
#define TE_STREAM_SUNSTAFF2		27
#define TE_STREAM_LIGHTNING		28
#define TE_STREAM_COLORBEAM		29
#define TE_STREAM_ICECHUNKS		30
#define TE_STREAM_GAZE			31
#define TE_STREAM_FAMINE		32
#define TE_STREAM_LIGHTNING_SMALL	24
#define TE_LIGHT_PULSE			33

// TYPES -------------------------------------------------------------------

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

// EXTERNAL FUNCTION PROTOTYPES --------------------------------------------

// PUBLIC FUNCTION PROTOTYPES ----------------------------------------------

// PRIVATE FUNCTION PROTOTYPES ---------------------------------------------

static void ParseStream(int type);
static void ParseQuakeBeam(int type);
static stream_t *NewStream(int ent, int tag);
static entity_t *NewStreamEntity(void);

// EXTERNAL DATA DECLARATIONS ----------------------------------------------

// PUBLIC DATA DEFINITIONS -------------------------------------------------

// PRIVATE DATA DEFINITIONS ------------------------------------------------

static stream_t cl_Streams[MAX_STREAMS];
static entity_t StreamEntities[MAX_STREAM_ENTITIES];
static int StreamEntityCount;
//static sfx_t *cl_sfx_wizhit;
//static sfx_t *cl_sfx_knighthit;
static sfx_t *cl_sfx_tink1;
static sfx_t *cl_sfx_ric1;
static sfx_t *cl_sfx_ric2;
static sfx_t *cl_sfx_ric3;
static sfx_t *cl_sfx_r_exp3;
/* Quake's copies, for temp entities Quake's code raised (quake_tent.h,
 * #1213); NULL with no Quake PAK mounted. */
static struct {
	sfx_t *tink1, *ric1, *ric2, *ric3, *r_exp3, *wizhit, *knighthit;
} cl_qsfx;
#ifdef QUAKE2
static sfx_t *cl_sfx_imp;
static sfx_t *cl_sfx_rail;
#endif

// CODE --------------------------------------------------------------------

//==========================================================================
//
// CL_InitTEnts
//
//==========================================================================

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

/*
=================
CL_PrecacheTEntSounds

Split out of CL_InitTEnts so it can be re-run.  These handles are file-static
and are taken ONCE at startup, which makes them the thing most likely to be
left dangling by S_ClearPrecache dropping the sound table -- they are not in
cl.sound_precache, so nothing else re-takes them.  Must be called again after
every clear.  CL_InitTEnts itself cannot be re-run: it registers a cvar.
=================
*/
void CL_PrecacheTEntSounds (void)
{
	cl_qsfx.tink1 = CL_PrecacheQuakeTEntSound ("weapons/tink1.wav");
	cl_qsfx.ric1 = CL_PrecacheQuakeTEntSound ("weapons/ric1.wav");
	cl_qsfx.ric2 = CL_PrecacheQuakeTEntSound ("weapons/ric2.wav");
	cl_qsfx.ric3 = CL_PrecacheQuakeTEntSound ("weapons/ric3.wav");
	cl_qsfx.r_exp3 = CL_PrecacheQuakeTEntSound ("weapons/r_exp3.wav");
	cl_qsfx.wizhit = CL_PrecacheQuakeTEntSound ("wizard/hit.wav");
	cl_qsfx.knighthit = CL_PrecacheQuakeTEntSound ("hknight/hit.wav");
	cl_sfx_tink1 = S_PrecacheSound ("weapons/tink1.wav");
	cl_sfx_ric1 = S_PrecacheSound ("weapons/ric1.wav");
	cl_sfx_ric2 = S_PrecacheSound ("weapons/ric2.wav");
	cl_sfx_ric3 = S_PrecacheSound ("weapons/ric3.wav");
	cl_sfx_r_exp3 = S_PrecacheSound ("weapons/r_exp3.wav");
#ifdef QUAKE2
	cl_sfx_imp = S_PrecacheSound ("shambler/sattck1.wav");
	cl_sfx_rail = S_PrecacheSound ("weapons/lstart.wav");
#endif
}

void CL_InitTEnts(void)
{
	Cvar_RegisterVariable (&cl_truelightning);
	CL_PrecacheTEntSounds ();
}

//==========================================================================
//
// CL_ClearTEnts
//
//==========================================================================

/* Demo rewind (cl_demo.c, GitHub #76): streams are client state a message
 * creates and later frames advance, so a keyframe carries them. */
void CL_TEnts_SaveState (demostate_t *s)
{
	DemoState_Put (s, cl_Streams, sizeof(cl_Streams));
	DemoState_Put (s, StreamEntities, sizeof(StreamEntities));
	DemoState_Put (s, &StreamEntityCount, sizeof(StreamEntityCount));
}

void CL_TEnts_RestoreState (const byte **cur)
{
	DemoState_Get (cur, cl_Streams, sizeof(cl_Streams));
	DemoState_Get (cur, StreamEntities, sizeof(StreamEntities));
	DemoState_Get (cur, &StreamEntityCount, sizeof(StreamEntityCount));
}

void CL_ClearTEnts(void)
{
	memset(cl_Streams, 0, sizeof(cl_Streams));
}

//==========================================================================
//
// CL_ParseTEnt
//
//==========================================================================

void CL_ParseTEnt(void)
{
	CL_ParseTEntType (MSG_ReadByte());
}

/* Quake's copy for a Quake source, Hexen II's otherwise (or if Quake's
 * is missing). */
#define TEntSfx(name)	(quake && cl_qsfx.name ? cl_qsfx.name : cl_sfx_##name)

/* The body of CL_ParseTEnt for a type byte the caller has already read.
 * The HexenWorld parser (cl_hw_tent.inc) hands its effects that share this
 * numbering and payload straight to it rather than drawing them twice. */
void CL_ParseTEntType(int type)
{
	int quake;
	vec3_t pos;
#ifdef QUAKE2
	vec3_t endpos;
#endif
	dlight_t *dl;
	int rnd;
//	int colorStart, colorLength;

	type = QuakeTEnt_FromWire (type, &quake);
	switch (type)
	{
	case TE_WIZSPIKE:
	case TE_KNIGHTSPIKE:
	case TE_SPIKE:
	case TE_SUPERSPIKE:
	case TE_GUNSHOT:	// also Hexen II's melee hits on walls
		pos[0] = MSG_ReadCoord ();
		pos[1] = MSG_ReadCoord ();
		pos[2] = MSG_ReadCoord ();
		if (msg_badread)
			break;
#ifdef GLQUAKE
		R_AddDecal (pos, DECAL_IMPACT);
#endif
		/* r_particledesc (#1304 R1): FTEQW's te_ names, before the pe_ ones */
		if (!r_partscript_live ||
		    !R_PartScript_Effect (type == TE_WIZSPIKE ? "te_wizspike" :
					  type == TE_KNIGHTSPIKE ? "te_knightspike" :
					  type == TE_SPIKE ? "te_spike" :
					  type == TE_SUPERSPIKE ? "te_superspike" : "te_gunshot",
					  pos, NULL, 1, -1))
		{
			if (type == TE_WIZSPIKE)
				R_RunParticleEffect (pos, vec3_origin, 20, 30);
			else if (type == TE_KNIGHTSPIKE)
				R_RunParticleEffect (pos, vec3_origin, 226, 20);
			else
				R_RunParticleEffect (pos, vec3_origin, 0, type == TE_SPIKE ? 10 : 20);
		}
		/* Quake's scrag and death knight hits have their own sound
		 * (Ironwail Quake/cl_tent.c); Hexen II never played one. */
		if (quake && type == TE_WIZSPIKE && cl_qsfx.wizhit)
			S_StartSound (-1, 0, cl_qsfx.wizhit, pos, 1, 1);
		if (quake && type == TE_KNIGHTSPIKE && cl_qsfx.knighthit)
			S_StartSound (-1, 0, cl_qsfx.knighthit, pos, 1, 1);
		if (type != TE_SPIKE && type != TE_SUPERSPIKE)
			break;

		if (rand() % 5)
			S_StartSound (-1, 0, TEntSfx(tink1), pos, 1, 1);
		else
		{
			rnd = rand() & 3;
			if (rnd == 1)
				S_StartSound (-1, 0, TEntSfx(ric1), pos, 1, 1);
			else if (rnd == 2)
				S_StartSound (-1, 0, TEntSfx(ric2), pos, 1, 1);
			else
				S_StartSound (-1, 0, TEntSfx(ric3), pos, 1, 1);
		}
		break;

	case TE_TAREXPLOSION:	/* Quake's tarbaby (Ironwail Quake/cl_tent.c) */
		pos[0] = MSG_ReadCoord ();
		pos[1] = MSG_ReadCoord ();
		pos[2] = MSG_ReadCoord ();
		if (msg_badread)
			break;
		R_BlobExplosion (pos);
		S_StartSound (-1, 0, TEntSfx(r_exp3), pos, 1, 1);
		break;

	case TE_EXPLOSION:	// rocket explosion
		pos[0] = MSG_ReadCoord ();
		pos[1] = MSG_ReadCoord ();
		pos[2] = MSG_ReadCoord ();
		if (msg_badread)
			break;
#ifdef GLQUAKE
		R_AddDecal (pos, DECAL_SCORCH);
#endif
		R_ParticleExplosion (pos);
	//	break;	// why was this here???
		dl = CL_AllocDlight (0);
		VectorCopy (pos, dl->origin);
		dl->radius = 350;
		dl->die = cl.time + 0.5;
		dl->decay = 300;
		// Make the dynamic light red
		dl->color[0] = 0.8;
		dl->color[1] = 0.2;
		dl->color[2] = 0.2;
		dl->color[3] = 0.7;
		S_StartSound (-1, 0, TEntSfx(r_exp3), pos, 1, 1);
		break;

	case TE_LIGHTNING1:
	case TE_LIGHTNING2:
	case TE_LIGHTNING3:
		ParseQuakeBeam(type);
		break;

	case TE_STREAM_CHAIN:
	case TE_STREAM_SUNSTAFF1:
	case TE_STREAM_SUNSTAFF2:
	case TE_STREAM_LIGHTNING:
	case TE_STREAM_LIGHTNING_SMALL:
	case TE_STREAM_COLORBEAM:
	case TE_STREAM_ICECHUNKS:
	case TE_STREAM_GAZE:
	case TE_STREAM_FAMINE:
		ParseStream(type);
		break;

	case TE_LAVASPLASH:
		pos[0] = MSG_ReadCoord ();
		pos[1] = MSG_ReadCoord ();
		pos[2] = MSG_ReadCoord ();
		R_LavaSplash (pos);
		break;

	case TE_TELEPORT:
		pos[0] = MSG_ReadCoord ();
		pos[1] = MSG_ReadCoord ();
		pos[2] = MSG_ReadCoord ();
		R_TeleportSplash (pos);
		break;

	case TE_LIGHT_PULSE:	// colored light pulse from model glow settings
	{
		int entidx = MSG_ReadShort();
		entity_t *tent;
		if (entidx < 0 || entidx >= MAX_EDICTS)
			break;		/* off the wire, signed: never index with it */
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
		break;
	}

	// SoT mod uses additional effect types beyond the standard range
	// For now, skip unknown types gracefully to prevent crashes
	default:
		Con_DPrintf ("%s: Unknown effect type %d, skipping\n", __thisfunc__, type);
		// Don't crash, just skip this effect
		break;
	}
}

//==========================================================================
//
// ParseQuakeBeam
//
//==========================================================================

/* Quake gamecode's lightning: the shambler, the player's lightning gun and
 * Chthon.  Only a server running Quake gamecode precaches the bolt models,
 * so a Hexen II or HexenWorld server's beam is still read and dropped. */
static void ParseQuakeBeam(int type)
{
	static const char *const names[] =
		{ "progs/bolt.mdl", "progs/bolt2.mdl", "progs/bolt3.mdl" };
	const char	*name = names[type == TE_LIGHTNING1 ? 0 : type == TE_LIGHTNING2 ? 1 : 2];
	qmodel_t	*models[4] = { NULL, NULL, NULL, NULL };
	vec3_t		source, dest;
	int		ent, i;

	ent = MSG_ReadShort();
	source[0] = MSG_ReadCoord();
	source[1] = MSG_ReadCoord();
	source[2] = MSG_ReadCoord();
	dest[0] = MSG_ReadCoord();
	dest[1] = MSG_ReadCoord();
	dest[2] = MSG_ReadCoord();

	for (i = 1; i < MAX_MODELS; i++)
		if (cl.model_precache[i] && !strcmp(cl.model_precache[i]->name, name))
		{
			models[0] = cl.model_precache[i];
			break;
		}
	/* Quake's beam lasts 0.2 seconds and replaces the entity's previous
	 * one.  Its start follows only the local player. */
	CL_CreateStream(type, ent, ent == cl.viewentity ? STREAM_ATTACHED : 0,
			0, 0.2, 0, models, source, dest, NULL);
}

//==========================================================================
//
// ParseStream
//
//==========================================================================

static void ParseStream(int type)
{
	int	ent, tag, flags, skin;
	vec3_t	source, dest;
	float	duration;
	stream_t	*stream;
	qmodel_t	*models[4];

	ent = MSG_ReadShort();
	flags = MSG_ReadByte();
	tag = flags&15;
	duration = (float)MSG_ReadByte()*0.05;
	skin = 0;
	if (type == TE_STREAM_COLORBEAM)
		skin = MSG_ReadByte();
	source[0] = MSG_ReadCoord();
	source[1] = MSG_ReadCoord();
	source[2] = MSG_ReadCoord();
	dest[0] = MSG_ReadCoord();
	dest[1] = MSG_ReadCoord();
	dest[2] = MSG_ReadCoord();

	/* The entity number came off the wire as a signed short and indexes
	 * cl_entities here (STREAM_ATTACHED) and every frame in CL_UpdateTEnts.
	 * The payload is fully consumed by now, so a bad number costs this one
	 * stream and nothing else in the packet.  Reachable from any HexenWorld
	 * server since #213 routed HW streams here. */
	if (ent < 0 || ent >= MAX_EDICTS)
	{
		Con_DPrintf ("%s: entity %d out of range\n", __thisfunc__, ent);
		return;
	}

	models[1] = models[2] = models[3] = NULL;
	switch (type)
	{
	case TE_STREAM_CHAIN:
		models[0] = Mod_ForName("models/stchain.mdl", true);
		break;
	case TE_STREAM_SUNSTAFF1:
		models[0] = Mod_ForName("models/stsunsf1.mdl", true);
		models[1] = Mod_ForName("models/stsunsf2.mdl", true);
		models[2] = Mod_ForName("models/stsunsf3.mdl", true);
		models[3] = Mod_ForName("models/stsunsf4.mdl", true);
		break;
	case TE_STREAM_SUNSTAFF2:
		models[0] = Mod_ForName("models/stsunsf5.mdl", true);
		models[2] = Mod_ForName("models/stsunsf3.mdl", true);
		models[3] = Mod_ForName("models/stsunsf4.mdl", true);
		break;
	case TE_STREAM_LIGHTNING:
		models[0] = Mod_ForName("models/stlghtng.mdl", true);
//		duration *= 2;
		break;
	case TE_STREAM_LIGHTNING_SMALL:
		models[0] = Mod_ForName("models/stltng2.mdl", true);
//		duration *= 2;
		break;
	case TE_STREAM_FAMINE:
		models[0] = Mod_ForName("models/fambeam.mdl", true);
		break;
	case TE_STREAM_COLORBEAM:
		models[0] = Mod_ForName("models/stclrbm.mdl", true);
		break;
	case TE_STREAM_ICECHUNKS:
		models[0] = Mod_ForName("models/stice.mdl", true);
		break;
	case TE_STREAM_GAZE:
		models[0] = Mod_ForName("models/stmedgaz.mdl", true);
		break;
	default:
		models[0] = NULL;
		break;
	}
	if (models[0] == NULL)
		Sys_Error("%s: bad type", __thisfunc__);

	if ((stream = NewStream(ent, tag)) == NULL)
	{
		Con_Printf("stream list overflow\n");
		return;
	}
	stream->type = type;
	stream->tag = tag;
	stream->flags = flags;
	stream->entity = ent;
	stream->skin = skin;
	stream->models[0] = models[0];
	stream->models[1] = models[1];
	stream->models[2] = models[2];
	stream->models[3] = models[3];
	stream->endTime = cl.time+duration;
	stream->lastTrailTime = 0;
	stream->fixed_dest = false;
	VectorCopy(source, stream->source);
	VectorCopy(dest, stream->dest);
	if (flags & STREAM_ATTACHED)
	{
		VectorSubtract(source, cl_entities[ent].origin, stream->offset);
	}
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
 * ParseStream does.  Returns false when nothing was created. */
qboolean CL_CreateStream (int type, int ent, int flags, int tag, float duration,
		int skin, qmodel_t *const models[4],
		const vec3_t source, const vec3_t dest, const vec3_t attach_origin)
{
	stream_t	*stream;

	if (ent < 0 || ent >= MAX_EDICTS)
		return false;
	if (!models[0])
		return false;
	if (type == TE_STREAM_SUNSTAFF1 && (!models[1] || !models[2] || !models[3]))
		return false;
	if (type == TE_STREAM_SUNSTAFF2 && (!models[2] || !models[3]))
		return false;

	if ((stream = NewStream(ent, tag)) == NULL)
	{
		Con_Printf("stream list overflow\n");
		return false;
	}
	memset (stream, 0, sizeof(*stream));
	stream->type = type;
	stream->tag = tag;
	stream->flags = flags;
	stream->entity = ent;
	stream->skin = skin;
	stream->models[0] = models[0];
	stream->models[1] = models[1];
	stream->models[2] = models[2];
	stream->models[3] = models[3];
	stream->endTime = cl.time + duration;
	stream->fixed_dest = true;
	VectorCopy (source, stream->source);
	VectorCopy (dest, stream->dest);
	if (flags & STREAM_ATTACHED)
	{
		const float	*org = attach_origin ? attach_origin : cl_entities[ent].origin;

		VectorSubtract (source, org, stream->offset);
	}
	return true;
}

void CL_CreateEffectStream (int effect, int tag,
		const vec3_t source, const vec3_t dest)
{
	stream_t *stream;

	/* Negative keys cannot collide with network entities and STREAM_ATTACHED
	 * is deliberately clear: persistent effects supply both endpoints. */
	if ((stream = NewStream (-effect - 1, tag)) == NULL)
		return;
	memset (stream, 0, sizeof(*stream));
	stream->type = TE_STREAM_CHAIN;
	stream->tag = tag;
	stream->entity = -effect - 1;
	stream->models[0] = Mod_ForName ("models/stchain.mdl", true);
	stream->endTime = cl.time + 0.1;
	VectorCopy (source, stream->source);
	VectorCopy (dest, stream->dest);
}

//==========================================================================
//
// NewStream
//
//==========================================================================

static stream_t *NewStream(int ent, int tag)
{
	stream_t	*stream;
	int	i;

	/* Slots fill from the front and expiration leaves the model in place.
	 * The first unused slot therefore ends both this search and the update
	 * pass. Check the key first: a fresh slot also matches entity/tag 0/0. */
	for (i = 0, stream = cl_Streams; i < MAX_STREAMS; i++, stream++)
	{
		if (stream->entity == ent && stream->tag == tag)
			return stream;
		if (!stream->models[0])
			break;
	}
	// Search for a free stream
	for (i = 0, stream = cl_Streams; i < MAX_STREAMS; i++, stream++)
	{
		if (!stream->models[0] || stream->endTime < cl.time)
			return stream;
	}
	return NULL;
}

/* A bolt can span many frames. Only the exact displacement determines
 * its angles, so slot reuse, demo rewind and even a trail moving the
 * source need no invalidation. Vertical beams bypass the cache: they
 * need no trig and a zero-initialized entry cannot match any other beam. */
static void StreamAngles (int slot, const vec3_t dist, float *pitch, float *yaw)
{
	static struct
	{
		vec3_t	delta;
		float	pitch, yaw;
	} cache[MAX_STREAMS];

	if (dist[1] == 0 && dist[0] == 0)
	{
		*yaw = 0;
		*pitch = dist[2] > 0 ? 90 : 270;
		return;
	}
	if (memcmp(dist, cache[slot].delta, sizeof(vec3_t)))
	{
		float forward = Q_sqrt(dist[0]*dist[0]+dist[1]*dist[1]);
		int y = (int)(atan2(dist[1], dist[0])*180/M_PI);
		int p = (int)(atan2(dist[2], forward)*180/M_PI);

		VectorCopy(dist, cache[slot].delta);
		cache[slot].yaw = y < 0 ? y + 360 : y;
		cache[slot].pitch = p < 0 ? p + 360 : p;
	}
	*yaw = cache[slot].yaw;
	*pitch = cache[slot].pitch;
}

//==========================================================================
//
// CL_UpdateTEnts
//
//==========================================================================

void CL_UpdateTEnts(void)
{
	int	i, j, offset;
	stream_t	*stream;
	vec3_t		dist, org;
	float		d;
	entity_t	*ent;
	float		yaw, pitch;

	// Update streams
	/* devstats, handed over here rather than by exporting StreamEntityCount,
	 * which is static to this file.  Read immediately BEFORE the reset, so
	 * it reports what the previous pass finished with -- one frame behind,
	 * and deliberately: this loop has an early return when the entity list
	 * fills, so a write at the end of the function would silently skip
	 * exactly the frames worth looking at.  uhexen2-a5nn.34 */
	dev_stats.streams = StreamEntityCount;
	StreamEntityCount = 0;
	for (i = 0, stream = cl_Streams; i < MAX_STREAMS; i++, stream++)
	{
		if (!stream->models[0])
			break;	// End of populated slots (see NewStream)
		if (stream->endTime < cl.time)
		{ // Inactive
			if (stream->type != TE_STREAM_LIGHTNING && stream->type != TE_STREAM_LIGHTNING_SMALL)
				continue;
			else if (stream->endTime + 0.25 < cl.time)
				continue;
		}

		if (stream->flags & STREAM_ATTACHED && stream->endTime >= cl.time)
		{ // Attach the start position to owner
			VectorAdd(cl_entities[stream->entity].origin, stream->offset, stream->source);
		}

		VectorSubtract(stream->dest, stream->source, dist);

		/* TrueLightning: override beam endpoint with current aim direction
		 * for the player's own lightning beams. Eliminates the visual lag
		 * between where you're aiming and where the beam renders. */
		if (cl_truelightning.value && !stream->fixed_dest &&
		    stream->entity == cl.viewentity &&
		    stream->endTime >= cl.time &&
		    (stream->type == TE_STREAM_LIGHTNING || stream->type == TE_STREAM_LIGHTNING_SMALL))
		{
			vec3_t	fwd;
			float	len = VectorLength(dist);
			if (len < 1) len = 600;

			AngleVectors (cl.viewangles, fwd, NULL, NULL);
			VectorMA (stream->source, len, fwd, stream->dest);
			VectorSubtract(stream->dest, stream->source, dist);
		}
		StreamAngles(i, dist, &pitch, &yaw);

		VectorCopy(stream->source, org);
		d = VectorNormalizeFast(dist);

		if (stream->type == TE_STREAM_ICECHUNKS)
		{
			offset = (int)(cl.time*40)%30;
			for (j = 0; j < 3; j++)
				org[j] += dist[j]*offset;
		}

		while (d > 0)
		{
			ent = NewStreamEntity();
			if (!ent)
				return;

			VectorCopy(org, ent->origin);
			ent->model = stream->models[0];
			ent->angles[0] = pitch;
			ent->angles[1] = yaw;

			switch (stream->type)
			{
			case TE_STREAM_CHAIN:
				ent->angles[2] = 0;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				break;
			case TE_STREAM_SUNSTAFF1:
				ent->angles[2] = (int)(cl.time*10)%360;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				//ent->frame = (int)(cl.time*20)%20;

				ent = NewStreamEntity();
				if (!ent)
					return;
				VectorCopy(org, ent->origin);
				ent->model = stream->models[1];
				ent->angles[0] = pitch;
				ent->angles[1] = yaw;
				ent->angles[2] = (int)(cl.time*50)%360;
				ent->drawflags = MLS_ABSLIGHT|DRF_TRANSLUCENT;
				ent->abslight = 128;
				break;
			case TE_STREAM_SUNSTAFF2:
				ent->angles[2] = (int)(cl.time*10)%360;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				ent->frame = (int)(cl.time*10)%8;
				break;
			case TE_STREAM_LIGHTNING:
				if (stream->endTime < cl.time)
				{//fixme: keep last non-translucent frame and angle
					ent->drawflags = MLS_ABSLIGHT|DRF_TRANSLUCENT;
					ent->abslight = 128 + (stream->endTime - cl.time)*192;
				}
				else
				{
					ent->angles[2] = rand() % 360;
					ent->drawflags = MLS_ABSLIGHT;
					ent->abslight = 128;
					ent->frame = rand() % 6;
				}
				break;
			case TE_STREAM_LIGHTNING_SMALL:
				if (stream->endTime < cl.time)
				{
					ent->drawflags = MLS_ABSLIGHT|DRF_TRANSLUCENT;
					ent->abslight = 128 + (stream->endTime - cl.time)*192;
				}
				else
				{
					ent->angles[2] = rand() % 360;
					ent->frame = rand() % 6;
					ent->drawflags = MLS_ABSLIGHT;
					ent->abslight = 128;
				}
				break;
			case TE_STREAM_FAMINE:
				ent->angles[2] = rand() % 360;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				ent->frame = 0;
				break;
			case TE_STREAM_COLORBEAM:
				ent->angles[2] = 0;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				ent->skinnum = stream->skin;
				break;
			case TE_STREAM_GAZE:
				ent->angles[2] = 0;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				ent->frame = (int)(cl.time*40)%36;
				break;
			case TE_STREAM_ICECHUNKS:
				ent->angles[2] = rand() % 360;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				ent->frame = rand() % 5;
				break;
			case TE_LIGHTNING1:
			case TE_LIGHTNING2:
			case TE_LIGHTNING3:
				ent->angles[2] = rand() % 360;
				ent->drawflags = MLS_ABSLIGHT;
				ent->abslight = 128;
				break;

			default:
				ent->angles[2] = 0;
			}

			for (j = 0; j < 3; j++)
				org[j] += dist[j]*30;

			d -= 30;
		}

		if (stream->type == TE_STREAM_SUNSTAFF1 || stream->type == TE_STREAM_SUNSTAFF2)
		{
			if (stream->lastTrailTime+0.2 < cl.time)
			{
				stream->lastTrailTime = cl.time;
				R_SunStaffTrail(stream->source, stream->dest);
			}

			ent = NewStreamEntity();
			if (ent == NULL)
				return;

			VectorCopy(stream->dest, ent->origin);
			ent->model = stream->models[2];
			ent->drawflags = MLS_ABSLIGHT;
			ent->abslight = 128;
			ent->scale = 80 + (rand() & 15);
			//ent->frame = (int)(cl.time*20)%20;

			ent = NewStreamEntity();
			if (ent == NULL)
				return;

			VectorCopy(stream->dest, ent->origin);
			ent->model = stream->models[3];
			ent->drawflags = MLS_ABSLIGHT|DRF_TRANSLUCENT;
			ent->abslight = 128;
			ent->scale = 150 + (rand() & 15);
		}
	}
}

//==========================================================================
//
// NewStreamEntity
//
//==========================================================================

static entity_t *NewStreamEntity(void)
{
	entity_t	*ent;

	if (cl_numvisedicts == MAX_VISEDICTS)
		return NULL;
	if (StreamEntityCount == MAX_STREAM_ENTITIES)
		return NULL;

	ent = &StreamEntities[StreamEntityCount++];
	memset(ent, 0, sizeof(*ent));
	cl_visedicts[cl_numvisedicts++] = ent;
	ent->colormap = vid.colormap;

	return ent;
}

