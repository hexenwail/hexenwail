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
extern stream_t *CL_ReserveEffectStream (int effect, int tag, double now);
extern int CL_InstallStream (int type, int ent, int flags, int tag, float duration,
        int skin, qmodel_t *const models[4], const vec3_t source, const vec3_t dest,
        const vec3_t origin, double now, int fixed);
extern void CL_DrawStreams (byte *colormap, float aim);

// EXTERNAL DATA DECLARATIONS ----------------------------------------------

// PUBLIC DATA DEFINITIONS -------------------------------------------------

// PRIVATE DATA DEFINITIONS ------------------------------------------------

_Static_assert (sizeof(stream_t) == (sizeof(void *) == 8 ? 104 : 84) &&
                offsetof(stream_t, source) == (sizeof(void *) == 8 ? 56 : 36), "Rust stream ABI");
extern stream_t cl_Streams[MAX_STREAMS];
extern entity_t StreamEntities[MAX_STREAM_ENTITIES];
extern int StreamEntityCount;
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
const demo_region_t CL_TEnts_Regions[] = {
	DEMO_REGION(cl_Streams),
	DEMO_REGION(StreamEntities),
	DEMO_REGION(StreamEntityCount),
};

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

	if (CL_InstallStream (type, ent, flags, tag, duration, skin, models,
	                      source, dest, cl_entities[ent].origin, cl.time, false) < 0)
		Con_Printf ("stream list overflow\n");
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
