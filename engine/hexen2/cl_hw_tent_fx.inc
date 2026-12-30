/*
 * cl_hw_tent_fx.inc -- what HexenWorld's temp entities draw and play, for
 * the integrated client.  GitHub #213, part 2.
 *
 * Textually included by cl_hw_tent.inc, after the TE_* table, so that
 * scripts/hw_tent_test.c drives this code through the same stubs as the
 * reader.  Transcribed from the original HexenWorld client's cl_tent.c
 * (engine/hexenworld/client/cl_tent.c, deleted in 036a0b531): CL_ParseTEnt,
 * CL_AllocExplosion, CL_UpdateExplosions and the think functions after it.
 * Models, sounds, timings, counts and colours are the original's, and so
 * is the order of the rand() draws that feed each effect -- including the
 * ones that pick a model last (HWCL_TryPlaceDebris, HWCL_EmitBurstSprite).
 * The exception: a few draws whose result the original computed and never
 * used (an ftemp in the grenade thinks, a teleport flash's avel with no
 * rotate flag) are dropped.  Where this file departs from the original in
 * anything else, the comment at that spot says why.
 *
 * Three things the original leaned on that the integrated client does not
 * have, and what stands in for them:
 *
 *  - FindState(n), which looked entity n up in the latest packet (and
 *    returned cl.simorg for the local player).  HWCL_TEntEntityOrigin below
 *    range-checks n and then asks cl_hw.c's HWCL_EntityStateOrigin, which
 *    reads hwcl_server_state -- the same latest-packet record -- and the
 *    predicted origin for the local player.
 *
 *  - Its own stream list.  Streams are drawn by Hexen II's cl_stream.rs, which
 *    already renders every HW stream that arrives as a wire TE_STREAM_*;
 *    the effects that built streams directly (ice storm, hammer and chain
 *    lightning, sunstaff, cube beam) do so through CL_CreateStream.
 *
 *  - CL_NewTempEntity, which handed out entities in a visedict array of
 *    structs.  Hexen II's cl_visedicts is an array of pointers, so each
 *    explosion slot owns one entity_t here, the way cl_stream.rs's streams
 *    and cl_effect.c's effects own theirs.
 *
 * Every model is looked up with Mod_ForName (..., false) on first use per
 * map, and a missing one is remembered as missing: the effect that wanted
 * it draws nothing, and nothing ever reaches Sys_Error or a NULL deref.
 * HW sounds are precached in HWCL_LoadSounds, so Hexen II single player
 * never asks for a HW-only asset.
 */

/* The original's MAX_EXPLOSIONS.  Fixed, with its overflow rule: when every
 * slot is live, the one that started longest ago is reused. */
#define HWCL_MAX_EXPLOSIONS	128

#define HWEX_ROTATE		1
#define HWEX_COLLIDE		2
#define HWEX_STILL_FRAME	4

/* cl_stream.rs's STREAM_ATTACHED, and the stream numbers, which the two games
 * share.  HWTE_STREAM_CHAIN / _FAMINE are in the TE_* enum already. */
#define HWCL_STREAM_ATTACHED	16

/* The model skin range; 100 and up selects gfx/skin*.lmp in the GL alias
 * renderer, and above 255 it is a Sys_Error there. */
#define HWCL_MAX_MODEL_SKIN	100

/* Called with each entity as it goes into cl_visedicts.  Nothing in the
 * engine; hw_tent_test.c defines it to snapshot the entity and prove that
 * nothing writes it again that frame. */
#ifndef HWCL_TENT_LINKED
#define HWCL_TENT_LINKED(ent)	((void)0)
#endif

typedef struct hwcl_explosion_s hwcl_explosion_t;

/* Numeric frame updates handled by HWCL_StepExplosion. */
enum { HWANIM_NONE, HWANIM_MISSILE, HWANIM_TELEPORT, HWANIM_SWORD,
       HWANIM_ZAP, HWANIM_FIREBALL, HWANIM_SUNBALL, HWANIM_SMOKE_RING };

struct hwcl_explosion_s
{
	vec3_t		origin;
	vec3_t		oldorg;		/* position last frame */
	double		startTime;
	double		endTime;
	vec3_t		velocity;
	vec3_t		accel;
	vec3_t		angles;
	vec3_t		avel;		/* angular velocity */
	int		flags;		/* drawflags */
	int		abslight;
	int		exflags;	/* HWEX_* */
	int		skin;
	int		scale;
	int		animation;
	qmodel_t	*model;		/* NULL: slot is free */
	void		(*frameFunc) (hwcl_explosion_t *ex);
	float		data;
	/* Set on first link.  Until then the update clears the slot's entity
	 * before filling it, which is what stops alias lerp state carrying
	 * over from the slot's previous tenant; it also feeds the "drew N
	 * new" developer trace. */
	qboolean	drawn;
	int		trail;		/* H2 trail for HWCL_UpdateShot */
};
_Static_assert (offsetof(hwcl_explosion_t, oldorg) == 12 &&
		offsetof(hwcl_explosion_t, startTime) == 24 && offsetof(hwcl_explosion_t, endTime) == 32 &&
		offsetof(hwcl_explosion_t, velocity) == 40 && offsetof(hwcl_explosion_t, accel) == 52 &&
		offsetof(hwcl_explosion_t, angles) == 64 && offsetof(hwcl_explosion_t, avel) == 76 &&
		offsetof(hwcl_explosion_t, abslight) == 92 && offsetof(hwcl_explosion_t, skin) == 100 &&
		offsetof(hwcl_explosion_t, scale) == 104 && offsetof(hwcl_explosion_t, animation) == 108,
		"cl_tent.rs ExplosionMotion layout");
_Static_assert (offsetof(hwcl_explosion_t, model) == 112, "cl_tent.rs ExplosionMotion size");

_Static_assert (HWANIM_MISSILE == 1 && HWANIM_TELEPORT == 2, "cl_tent.rs flash kinds");
extern void HWCL_MissileFlash (hwcl_explosion_t *ex, const vec3_t pos, double now,
		float pitch, float yaw, int roll, int (*draw)(void));
extern void HWCL_TeleportFlash (hwcl_explosion_t *ex, const vec3_t pos, double now,
		int skin, int skin_count);

static hwcl_explosion_t	hwcl_explosions[HWCL_MAX_EXPLOSIONS];
/* One per slot, handed to the renderer by pointer.  The invariant that
 * keeps this safe: an entity is written ONLY by HWCL_UpdateTempEntities,
 * at the moment it is linked, and each slot is visited once per frame.
 * Allocation never touches it -- with the pool full, HWCL_AllocExplosion
 * reuses a live slot, and a think function allocating mid-update would
 * otherwise zero an entity already sitting in cl_visedicts, which the sky
 * pass then dereferences (e->model->type).  A slot reused after it was
 * linked keeps drawing its old contents for the rest of that frame; the
 * new explosion first draws on the next. */
static entity_t		hwcl_explosion_ents[HWCL_MAX_EXPLOSIONS];
/* Bumped by every allocation of the slot, so the update can tell that a
 * think function reused the very slot it is running in. */
static unsigned int	hwcl_explosion_gen[HWCL_MAX_EXPLOSIONS];
extern int HWCL_AllocExplosionSlot (void *pool, unsigned int *generations, int count,
		size_t stride, size_t model_offset, size_t start_offset, double now);
_Static_assert (HWEX_ROTATE == 1 && HWEX_COLLIDE == 2 && HWEX_STILL_FRAME == 4,
		"cl_tent.rs explosion motion flags");
enum { HWFRAME_RETIRED = -2, HWFRAME_DELAYED = -1 };
extern int HWCL_StepExplosion (hwcl_explosion_t *ex, double now, double dt,
		int frames, float data, int (*empty)(vec3_t));

/* Running totals, read by the developer trace and by hw_tent_test.c. */
static int	hwcl_tent_allocs;
static int	hwcl_tent_streams;
static int	hwcl_tent_linked;

static float	hwcl_ice_sound_time = .6;
static int	hwcl_multigrenade_channel;

/* ------------------------------------------------------------------ */
/* models                                                              */
/* ------------------------------------------------------------------ */

enum
{
	HWM_GEN_EXPL, HWM_SM_EXPLD, HWM_BG_EXPLD, HWM_FL_EXPLD,
	HWM_ARROWHIT, HWM_WHTSMK1, HWM_REDSMK1,
	HWM_SPLNTER1, HWM_SPLNTER2, HWM_SPLNTER3, HWM_SPLNTER4,
	HWM_SHARD1, HWM_SHARD2, HWM_SHARD3, HWM_SHARD4, HWM_SHARD5,
	HWM_METLCHK1, HWM_METLCHK2, HWM_METLCHK3, HWM_METLCHK4,
	HWM_FLESH1, HWM_FLESH2, HWM_FLESH3,
	HWM_SCHUNK1, HWM_SCHUNK2, HWM_SCHUNK3, HWM_SCHUNK4,
	HWM_CLSHARD1, HWM_CLSHARD2, HWM_CLSHARD3, HWM_CLSHARD4,
	HWM_LEAFCHK1, HWM_LEAFCHK2, HWM_LEAFCHK3,
	HWM_HAY1, HWM_HAY2, HWM_HAY3,
	HWM_CLTHCHK1, HWM_CLTHCHK2, HWM_CLTHCHK3,
	HWM_SHARD, HWM_TEMPMETR, HWM_SUCWP2P,
	HWM_SFLESH1, HWM_SFLESH2, HWM_SFLESH3,
	HWM_GHOST, HWM_BONESHRD, HWM_ICEHIT, HWM_HANDFX,
	HWM_TELEPORT, HWM_TELESMK2, HWM_VORPSHOK, HWM_SPARK, HWM_XPSPBLUE,
	HWM_SPARK0, HWM_BLAST, HWM_STSUNSF1, HWM_STSUNSF2, HWM_STSUNSF3,
	HWM_STSUNSF4, HWM_XPLOD29, HWM_FCIRCLE, HWM_BSPARK, HWM_SM_BLUE,
	HWM_NULL, HWM_AXPLSN_1, HWM_AXPLSN_2, HWM_AXPLSN_5,
	HWM_FIREWAL1, HWM_FIREWAL4, HWM_FIREWAL5, HWM_FLAMESTR, HWM_FBOOM,
	HWM_SUCWP1P, HWM_AXBLADE, HWM_AXTAIL, HWM_DRGNBALL, HWM_RING,
	HWM_VORPSHOT, HWM_ICESHOT1, HWM_ICESHOT2, HWM_LBALL, HWM_MUZZLE1,
	HWM_STICE, HWM_STLGHTNG, HWM_STCLRBM,
	HWM_COUNT
};

_Static_assert (HWM_SPLNTER1 == 7 && HWM_GHOST == 46 && HWM_COUNT == 87,
		"cl_tent.rs effect model layout");
extern int HWCL_TryTEntModel (int id, qmodel_t **out, const char **missing);
extern void HWCL_ClearTEntModels (void);

/* Resolved on first use and then remembered, found or not: a missing
 * model is one filesystem search per map, not one per explosion. */
static int HWCL_TryEffectModel (int id, qmodel_t **model)
{
	const char *missing = NULL;
	int status = HWCL_TryTEntModel (id, model, &missing);
	if (!status && missing)
		Con_DPrintf ("HexenWorld temp entity model %s not found; "
				"its effects will not draw\n", missing);
	return status;
}

static qmodel_t *HWCL_TEntModel (int id)
{
	qmodel_t *model = NULL;
	Host_Propagate (HWCL_TryEffectModel (id, &model));
	return model;
}

/* ------------------------------------------------------------------ */
/* sounds                                                              */
/* ------------------------------------------------------------------ */

enum
{
	HWS_RIC1, HWS_RIC2, HWS_RIC3, HWS_R_EXP3, HWS_EXPLODE,
	HWS_BONEHIT, HWS_BONEWAL, HWS_BONEPHIT, HWS_RAVENDIE, HWS_RAVENGO,
	HWS_ICEFLESH, HWS_ICEWALL, HWS_ICESHATTER, HWS_ICESTORM,
	HWS_SUNSTAFF, HWS_SUNHIT, HWS_LIGHTNING1, HWS_LIGHTNING2,
	HWS_AXEBOUNCE, HWS_FIREBALL, HWS_PURIFY2, HWS_TELEFRAG,
	HWS_BIG_GIB, HWS_GIB1, HWS_GIB2, HWS_PURIFY1_FIRE, HWS_PURIFY1_HIT,
	HWS_ACIDHIT, HWS_DROPFIZZLE, HWS_FLAMEEND,
	HWS_TELEPORT1, HWS_TELEPORT2, HWS_TELEPORT3, HWS_TELEPORT4,
	HWS_TELEPORT5,
	HWS_COUNT
};

_Static_assert (HWS_EXPLODE == 4 && HWS_COUNT == 35, "cl_tent.rs sound bank layout");
static sfx_t	*hwcl_tent_sfx[HWS_COUNT];

extern int HWCL_TryPrecacheTEntSounds (sfx_t *out[HWS_COUNT]);
static int HWCL_PrecacheTEntSounds (void)
{
	return HWCL_TryPrecacheTEntSounds (hwcl_tent_sfx);
}

extern int HWCL_TryTEntSound (int channel, sfx_t *sample, vec3_t pos);
static int HWCL_TrySoundChan (int channel, int id, vec3_t pos)
{
	return HWCL_TryTEntSound (channel, hwcl_tent_sfx[id], pos);
}

static void HWCL_TEntSoundChan (int entchannel, int id, vec3_t pos)
{
	Host_Propagate (HWCL_TrySoundChan (entchannel, id, pos));
}

static void HWCL_TEntSound (int id, vec3_t pos)
{
	HWCL_TEntSoundChan (0, id, pos);
}

_Static_assert (HWS_RIC1 == 0 && HWS_RIC2 == 1 && HWS_RIC3 == 2, "HW ricochet bank");
_Static_assert (HWTE_HWBONEPOWER2 == 36 && HWTE_ICEHIT == 42 && HWTE_HWTELEPORT == 49 &&
		HWTE_PLAYER_DEATH == 57 && HWTE_HWBONERIC == 67, "cl_tent.rs sound variants");
_Static_assert (HWS_BONEHIT == 5 && HWS_BONEWAL == 6 && HWS_ICEFLESH == 10 && HWS_ICEWALL == 11 &&
		HWS_ICESHATTER == 12 && HWS_TELEFRAG == 21 && HWS_BIG_GIB == 22 && HWS_GIB1 == 23 &&
		HWS_GIB2 == 24 && HWS_TELEPORT1 == 30, "cl_tent.rs sound slots");
_Static_assert (HWTE_LIGHTNING_HAMMER == 46 && HWTE_SWORD_EXPLOSION == 50 &&
		HWTE_LIGHTNINGEXPLODE == 78 && HWS_LIGHTNING1 == 16 && HWS_LIGHTNING2 == 17,
		"cl_tent.rs lightning sounds");
extern int HWCL_EffectSound (int type, int variant, int (*draw)(void));

static void HWCL_PlayEffectSound (int type, int variant, vec3_t pos)
{
	int id = HWCL_EffectSound (type, variant, rand);
	if (id >= 0)
		HWCL_TEntSoundChan (type == HWTE_HWBONEPOWER2 ? 1 : 0, id, pos);
}

_Static_assert (HWTE_HWBONEPOWER == 35 && HWTE_HWBONEPOWER2 == 36 && HWTE_HWBONERIC == 67 && HWS_BONEPHIT == 7,
		"cl_tent.rs bone impacts");
typedef struct { int radius, color, count; } hwcl_bone_particles_t;
extern hwcl_bone_particles_t HWCL_BoneParticles (int type, int count, int roll);

static void HWCL_BoneImpact (int type, vec3_t pos, int count)
{
#ifdef GLQUAKE
	if (type != HWTE_HWBONEPOWER2) /* variant-specific decal already handled */
		R_AddDecal (pos, type == HWTE_HWBONEPOWER ? DECAL_SCORCH : DECAL_IMPACT);
#endif
	hwcl_bone_particles_t p = HWCL_BoneParticles (type, count, rand());
	R_RunParticleEffect4 (pos, p.radius, p.color, pt_grav, p.count);
}

/* ------------------------------------------------------------------ */
/* pool                                                                */
/* ------------------------------------------------------------------ */

/* Level change, connect and disconnect.  Also forgets every model lookup:
 * CL_ClearState's Host_ClearMemory lets mod_known recycle sprite slots, so
 * a pointer kept across maps could name a different model.  The sound
 * handles go too; HWCL_LoadSounds takes them again. */
static void HWCL_ClearTempEntities (void)
{
	memset (hwcl_explosions, 0, sizeof(hwcl_explosions));
	memset (hwcl_explosion_ents, 0, sizeof(hwcl_explosion_ents));
	HWCL_ClearTEntModels ();
	memset (hwcl_tent_sfx, 0, sizeof(hwcl_tent_sfx));
	hwcl_ice_sound_time = .6;
}

/* Only the simulation slot is recycled. Its linked entity stays live. */
static hwcl_explosion_t *HWCL_AllocExplosion (void)
{
	int idx = HWCL_AllocExplosionSlot (hwcl_explosions, hwcl_explosion_gen,
			HWCL_MAX_EXPLOSIONS, sizeof(hwcl_explosion_t),
			offsetof(hwcl_explosion_t, model), offsetof(hwcl_explosion_t, startTime), cl.time);
	hwcl_tent_allocs++;
	return &hwcl_explosions[idx];
}

/* Every explosion is made through this: no model, no explosion.  The
 * original set ex->model after allocating and then read
 * ex->model->numframes, which is the NULL deref this refuses to have. */
static hwcl_explosion_t *HWCL_NewExplosion (int model)
{
	qmodel_t		*mod;
	hwcl_explosion_t	*ex;

	mod = HWCL_TEntModel (model);
	if (!mod)
		return NULL;
	ex = HWCL_AllocExplosion ();
	ex->model = mod;
	return ex;
}

static void HWCL_EmitTeleportSmoke (qmodel_t *model, const vec3_t origin,
		const vec3_t velocity, double start, double end)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	VectorCopy (origin, ex->origin);
	VectorCopy (velocity, ex->velocity);
	ex->startTime = start;
	ex->endTime = end;
	ex->flags = DRF_TRANSLUCENT;
}

static int HWCL_TryPlaySound (int id, vec3_t pos)
{
	return HWCL_TryTEntSound (0, hwcl_tent_sfx[id], pos);
}

static void HWCL_EmitTeleportFlash (qmodel_t *model, const vec3_t pos, double now, int skin)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_TeleportFlash (ex, pos, now, skin, HWCL_MAX_MODEL_SKIN);
}

_Static_assert (HWM_TELEPORT == 50 && HWM_TELESMK2 == 51, "cl_tent.rs teleport models");
extern int HWCL_TryTeleport (vec3_t pos, double now, int skin, int (*draw)(void),
		int (*play)(int, vec3_t), int (*resolve)(int, qmodel_t **),
		void (*flash)(qmodel_t *, const vec3_t, double, int),
		void (*sincos_deg)(float, float *, float *),
		void (*emit)(qmodel_t *, const vec3_t, const vec3_t, double, double));

extern void HWCL_ImpactSprite (hwcl_explosion_t *ex, const vec3_t pos,
		const vec3_t direction, double now, int frames);

static hwcl_explosion_t *HWCL_NewImpactSprite (int model, const vec3_t pos, const vec3_t direction)
{
	hwcl_explosion_t *ex = HWCL_NewExplosion (model);
	if (ex)
		HWCL_ImpactSprite (ex, pos, direction, cl.time, ex->model->numframes);
	return ex;
}


/* cl_muzzle_hw (#574): ex, just filled in, is a flyer that may be the shot
 * our own gun fired; cl_muzzle.c judges it and may draw it from the gun.
 * Nothing happens with the cvar 0. */
static void HWCL_TEntMuzzle (int type, hwcl_explosion_t *ex)
{
	int	slot = (int)(ex - hwcl_explosions);

	CL_Muzzle_NewHWTEnt (type, slot, hwcl_explosion_gen[slot],
			&hwcl_explosion_ents[slot], ex->origin, ex->velocity);
}

/* FindState, range-checked.  Entity 0 is the world, which is never in a
 * packet, so the original never found it either. */
static qboolean HWCL_TEntEntityOrigin (int ent, vec3_t origin)
{
	if (ent < 1 || ent >= HWCL_MAX_ENTITIES)
		return false;
	return HWCL_EntityStateOrigin (ent, origin);
}

_Static_assert (HWM_STSUNSF1 == 57 && HWM_STSUNSF2 == 58 && HWM_STSUNSF3 == 59 &&
		HWM_STSUNSF4 == 60 && HWM_STICE == 84 && HWM_STLGHTNG == 85 && HWM_STCLRBM == 86,
		"cl_tent.rs generated stream layers");
enum { HWBEAM_SUN, HWBEAM_POWER, HWBEAM_BURST, HWBEAM_CUBE, HWBEAM_STORM, HWBEAM_CHAIN };
_Static_assert (HWTE_STREAM_SUNSTAFF1 == 26 && HWTE_STREAM_SUNSTAFF2 == 27 &&
		HWTE_STREAM_LIGHTNING == 28 && HWTE_STREAM_COLORBEAM == 29 &&
		HWTE_STREAM_ICECHUNKS == 30 && HWCL_STREAM_ATTACHED == 16, "cl_tent.rs beam profiles");
typedef struct { int type, flags, skin; float duration; int status; qmodel_t *models[4]; } hwcl_beam_t;
extern hwcl_beam_t HWCL_ResolveBeam (int profile, int tag, int (*draw)(void),
		int (*resolve)(int, qmodel_t **));

static int HWCL_SubmitBeam (hwcl_beam_t *beam, int ent, int tag,
		const vec3_t source, const vec3_t dest, const vec3_t attach_origin)
{
	if (!CL_CreateStream (beam->type, ent, beam->flags, tag, beam->duration, beam->skin,
			beam->models, source, dest, attach_origin))
		return false;
	hwcl_tent_streams++;
	return true;
}

/* attach_origin is where ent is now, from HWCL_TEntEntityOrigin; needed
 * only with HWCL_STREAM_ATTACHED, NULL otherwise. */
static qboolean HWCL_TEntStream (int profile, int ent, int tag,
		const vec3_t source, const vec3_t dest, const vec3_t attach_origin)
{
	const int valid = ent >= 0 && ent < HWCL_MAX_ENTITIES;
	hwcl_beam_t beam = HWCL_ResolveBeam (profile, tag, rand, valid ? HWCL_TryEffectModel : NULL);
	if (!valid || beam.status)
	{
		Host_Propagate (beam.status);
		return false;
	}
	return HWCL_SubmitBeam (&beam, ent, tag, source, dest, attach_origin) != 0;
}

_Static_assert (HWBEAM_STORM == 4, "cl_tent.rs storm profile");
extern int HWCL_TryStorm (int ent, vec3_t origin, float *clock, double dt,
		int (*sound)(vec3_t), int (*draw)(void), int (*resolve)(int, qmodel_t **),
		int (*submit)(hwcl_beam_t *, int, int, const vec3_t, const vec3_t, const vec3_t));

static int HWCL_StormSound (vec3_t org)
{
	return HWCL_TryTEntSound (0, hwcl_tent_sfx[HWS_ICESTORM], org);
}

extern void HWCL_TEntVecToAngles (const vec3_t vec, vec3_t ang);
_Static_assert (HWEX_ROTATE == 1 && MLS_ABSLIGHT == 7 && DRF_TRANSLUCENT == 128 &&
		SCALE_TYPE_XYONLY == 8, "cl_tent.rs flash styles");
extern void HWCL_InitCrossbowHit (hwcl_explosion_t *ex, double now, const vec3_t pos,
		const vec3_t direction, const vec3_t angles, int (*spin_draw)(void));
_Static_assert (HWM_ARROWHIT == 4 && HWM_WHTSMK1 == 5, "cl_tent.rs crossbow layers");
extern int HWCL_TryReadCrossbowHit (int (*point)(vec3_t), int (*byte_read)(void),
		void (*decal)(const vec3_t, int, int, int), void (*orient)(const vec3_t, vec3_t),
		int (*emit)(int, const vec3_t, const vec3_t, const vec3_t));

static int HWCL_EmitCrossbowHit (int id, const vec3_t pos, const vec3_t direction, const vec3_t angles)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (id, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_InitCrossbowHit (ex, cl.time, pos, direction, angles, id == HWM_ARROWHIT ? rand : NULL);
	return 0;
}

extern int HWCL_ReadHitVariant (int type, vec3_t pos, int (*point)(vec3_t), int (*byte_read)(void));
#ifdef GLQUAKE
_Static_assert (HWTE_XBOWHIT == 40 && THINGTYPE_FLESH == 4 && DECAL_IMPACT == 0 &&
		DECAL_BLOOD == 1, "cl_tent.rs projectile decals");
extern int HWCL_ProjectileDecal (int type, int variant, int material);
static void HWCL_AddProjectileDecal (const vec3_t pos, int type, int variant, int material)
{
	int decal = HWCL_ProjectileDecal (type, variant, material);
	if (decal >= 0)
		R_AddDecal (pos, decal);
}
#endif
extern int HWCL_CubeBeam (const vec3_t cube, const vec3_t target, vec3_t source, vec3_t dest);

/* The byte-encoded direction every flying temp entity carries: angle and
 * pitch as 0..255 over a full turn (6.28, not 2*pi, as the gamecode
 * encodes it), scaled to speed. */
static void HWCL_TEntDirection (float angle, float pitch, float speed,
		vec3_t out)
{
	float	sinval, cosval;

	q_sincosrad (angle, &sinval, &cosval);
	out[0] = cosval;
	out[1] = sinval;
	q_sincosrad (pitch, &sinval, &cosval);
	out[0] *= cosval;
	out[1] *= cosval;
	out[2] = sinval;
	VectorScale (out, speed, out);
}

typedef struct { vec3_t angles, velocity; double duration; } hwcl_flight_t;
_Static_assert (HWM_TEMPMETR == 41 && HWM_SUCWP2P == 42 && HWM_AXBLADE == 75 &&
		HWM_AXTAIL == 76 && HWM_DRGNBALL == 77 && HWM_VORPSHOT == 79 &&
		HWM_ICESHOT1 == 80 && HWM_ICESHOT2 == 81 && HWM_LBALL == 82,
		"cl_tent.rs projectile models");
_Static_assert (HWTE_AXE == 70 && HWTE_SWORD_SHOT == 72 && HWTE_ICESHOT == 73 &&
		HWTE_LIGHTNINGBALL == 75 && HWTE_MEGAMETEOR == 76 && HWTE_ACID_BALL_FLY == 79,
		"cl_tent.rs projectile speeds");
_Static_assert (HWM_SUCWP1P == 74, "cl_tent.rs blood rain model");

extern void HWCL_InitFlyer (hwcl_explosion_t *ex, const vec3_t pos, const hwcl_flight_t *flight, double now);
extern void HWCL_InitShotLayer (hwcl_explosion_t *ex, int ice, int outer, int reused);


_Static_assert (HWTE_PLAYER_DEATH == 57 && HWTE_PURIFY1_EFFECT == 58 &&
		HWTE_BLOODRAIN == 69 && HWTE_LIGHTNINGBALL == 75, "cl_tent.rs directional payloads");
typedef struct {
	vec3_t origin;
	int yaw, pitch, force, style, distance, speed, length, health;
} hwcl_directional_t;
extern hwcl_directional_t HWCL_ReadDirectionalEffect (int type, void (*point)(vec3_t),
		int (*byte_read)(void), int (*short_read)(void));
extern int HWCL_TryShot (int type, const hwcl_directional_t *packet,
		void (*direction)(float, float, float, vec3_t), void (*basis)(vec3_t, vec3_t, vec3_t, vec3_t),
		int (*resolve)(int, qmodel_t **),
		hwcl_explosion_t *(*emit)(int, const vec3_t, const hwcl_flight_t *, qmodel_t *, int, hwcl_explosion_t *));
extern int HWCL_TryGibs (const hwcl_directional_t *packet, double now, double dt,
		int (*draw)(void), void (*direction)(float, float, float, vec3_t),
		int (*place)(const void *, int));
_Static_assert (HWS_PURIFY1_FIRE == 25 && HWS_PURIFY1_HIT == 26 && HWM_FCIRCLE == 62,
		"cl_tent.rs Purify impact");
extern int HWCL_TryPurifyImpact (hwcl_directional_t *packet,
		void (*direction)(float, float, float, vec3_t), void (*trail)(vec3_t, vec3_t),
		int (*sound)(int, vec3_t), int (*flash)(int, const vec3_t));
extern void HWCL_FlameStep (const vec3_t pos, int yaw, int pitch, vec3_t step,
		vec3_t spiral, void (*direction)(float, float, float, vec3_t));

/* Mod_PointInLeaf Sys_Errors on a NULL model, and cl.worldmodel is NULL
 * from svc_serverdata until the model list loads -- a window a temp entity
 * can arrive in.  Defence in depth, not the fix: today neither caller can
 * get here without a world (HWCL_ParseTempEntity drops every effect when
 * there is none, and HWCL_UpdateTempEntities returns first).  This keeps a
 * future caller from reaching the Sys_Error.  No world reads as solid. */
static int HWCL_TEntEmpty (vec3_t p)
{
	if (!cl.worldmodel)
		return false;
	return Mod_PointInLeaf (p, cl.worldmodel)->contents == CONTENTS_EMPTY;
}

/* ------------------------------------------------------------------ */
/* think functions                                                     */
/* ------------------------------------------------------------------ */

static void HWCL_MultiGrenadePieceThink (hwcl_explosion_t *ex);
static void HWCL_MultiGrenadePiece2Think (hwcl_explosion_t *ex);

extern int HWCL_GrenadeChannel (int *next, int channels, int roll);
extern int HWCL_GrenadeBurst (hwcl_explosion_t *parent, int roll);
extern int HWCL_TryGrenadePieces (hwcl_explosion_t *parent, int count, int (*draw)(void),
		int (*resolve)(int, qmodel_t **), void (*emit)(hwcl_explosion_t *, qmodel_t *, int));

static void HWCL_MultiGrenadeExplodeSound (hwcl_explosion_t *ex)
{
	int channel = HWCL_GrenadeChannel (&hwcl_multigrenade_channel, MAX_DYNAMIC_CHANNELS, rand());
	if (channel >= 0)
		HWCL_TEntSoundChan (channel, HWS_EXPLODE, ex->origin);
	ex->frameFunc = NULL;
}

extern float HWCL_LaunchGrenadePiece (hwcl_explosion_t *ex, double now, int frames,
		int kind, float power, int (*random_draw)(void), int rand_max);

static void HWCL_EmitGrenadePiece (hwcl_explosion_t *parent, qmodel_t *model, int kind)
{
	hwcl_explosion_t *missile = HWCL_AllocExplosion ();
	missile->model = model;
	/* Allocation may have replaced the parent. Read its state only now. */
	VectorCopy (parent->origin, missile->origin);
	if (kind == 1)
		missile->frameFunc = HWCL_MultiGrenadePiece2Think;
	else if (kind == 2)
		missile->frameFunc = HWCL_MultiGrenadePieceThink;
	missile->data = HWCL_LaunchGrenadePiece (missile, cl.time, model->numframes,
			kind, parent->data, rand, RAND_MAX);
}

static void HWCL_MultiGrenadeThink (hwcl_explosion_t *ex)
{
	ex->frameFunc = HWCL_MultiGrenadeExplodeSound;
	int count = HWCL_GrenadeBurst (ex, rand ());
	Host_Propagate (HWCL_TryGrenadePieces (ex, count, rand, HWCL_TryEffectModel, HWCL_EmitGrenadePiece));
}

_Static_assert (HWM_GEN_EXPL == 0 && HWM_BG_EXPLD == 2 && HWM_FL_EXPLD == 3,
		"cl_tent.rs grenade child models");
typedef struct { vec3_t origin; int model, boost; } hwcl_grenade_child_t;
extern int HWCL_ScheduleGrenadePiece (hwcl_explosion_t *ex, float *power, double now,
		int frames, int rising, int (*draw)(void), int rand_max);
extern int HWCL_TryGrenadeChildren (hwcl_explosion_t *parent, int count, int rising,
		int (*draw)(void), int rand_max, void (*read_origin)(hwcl_explosion_t *, vec3_t),
		int (*emit)(hwcl_explosion_t *, const hwcl_grenade_child_t *, int));
extern float HWCL_InitGrenadeChild (hwcl_explosion_t *ex, const hwcl_grenade_child_t *child,
		double now, int frames, float power, int rising);

static void HWCL_GrenadeOrigin (hwcl_explosion_t *parent, vec3_t origin)
{
	VectorCopy (parent->origin, origin);
}

static int HWCL_EmitGrenadeChild (hwcl_explosion_t *parent, const hwcl_grenade_child_t *child, int rising)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (child->model, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *missile = HWCL_AllocExplosion ();
	missile->model = model;
	missile->frameFunc = rising ? HWCL_MultiGrenadePiece2Think : HWCL_MultiGrenadePieceThink;
	/* Allocation can reuse the parent: read its power only now. */
	missile->data = HWCL_InitGrenadeChild (missile, child, cl.time, model->numframes, parent->data, rising);
	return 0;
}

static void HWCL_GrenadePieces (hwcl_explosion_t *ex, int rising)
{
	int count;

	ex->frameFunc = HWCL_MultiGrenadeExplodeSound;
	count = HWCL_ScheduleGrenadePiece (ex, &ex->data, cl.time, ex->model->numframes,
			rising, rand, RAND_MAX);
	if (count)
		Host_Propagate (HWCL_TryGrenadeChildren (ex, count, rising, rand, RAND_MAX,
				HWCL_GrenadeOrigin, HWCL_EmitGrenadeChild));
}

static void HWCL_MultiGrenadePieceThink (hwcl_explosion_t *ex)
{
	HWCL_GrenadePieces (ex, false);
}

static void HWCL_MultiGrenadePiece2Think (hwcl_explosion_t *ex)
{
	HWCL_GrenadePieces (ex, true);
}

_Static_assert (rt_smoke == 1 && rt_blood == 2 && rt_ice == 8 && rt_grensmoke == 18 &&
		(DRF_TRANSLUCENT | MLS_ABSLIGHT) == 135, "cl_tent.rs chunk presentation");
extern int HWCL_ChunkImpact (hwcl_explosion_t *ex, int material,
		float (*normalize)(vec3_t), int (*random_draw)(void));
extern int HWCL_StepChunk (hwcl_explosion_t *ex, int material, int moving,
		double now, double dt, double gravity, vec3_t smoke, int (*random_draw)(void));

static float HWCL_NormalizeFast (vec3_t velocity)
{
	return VectorNormalizeFast (velocity);
}

static void HWCL_ChunkThink (hwcl_explosion_t *ex)
{
	vec3_t smoke = {0};
	int trail, moving = HWCL_TEntEmpty (ex->origin);

	if (!moving)
	{
		int hit = HWCL_ChunkImpact (ex, (int)ex->data, HWCL_NormalizeFast, rand);
		if (hit > 0)
		{
			vec3_t dmin = {-40, -40, 10};
			vec3_t dmax = {40, 40, 40};
			R_RunParticleEffect2 (ex->origin, dmin, dmax, hit, pt_darken, 20);
		}
		else if (hit < 0)
			HWCL_TEntSound (HWS_DROPFIZZLE, ex->origin);
	}

	trail = HWCL_StepChunk (ex, (int)ex->data, moving, cl.time, host_frametime,
			movevars.gravity, smoke, rand);
	if (trail >= 0)
		R_RocketTrail (trail == rt_smoke ? smoke : ex->oldorg, ex->origin, trail);
}

_Static_assert (HWTE_METEORHIT == 37 && HWTE_ICEHIT == 42 && HWTE_AXE_EXPLODE == 52 &&
		HWTE_TIME_BOMB == 53 && HWTE_PURIFY2_EXPLODE == 56 && HWTE_ACIDBALL == 63 &&
		HWTE_ACIDBLOB == 64, "cl_tent.rs blast budget types");
_Static_assert (HWS_EXPLODE == 4 && HWS_PURIFY2 == 20 && HWS_ACIDHIT == 27,
		"cl_tent.rs blast sounds");
typedef struct { int sprites, before, after, full, sound; } hwcl_blast_budget_t;
extern hwcl_blast_budget_t HWCL_BlastBudget (int type, double dt);

_Static_assert (THINGTYPE_ICE == 18 && THINGTYPE_ACID == 21 && THINGTYPE_METEOR == 22,
		"cl_tent.rs impact materials");
typedef struct hwcl_impact_chunk_s hwcl_impact_chunk_t;
extern int HWCL_TryImpactChunks (const vec3_t pos, int material, int shatter, int count,
		int (*resolve)(int, qmodel_t **),
		void (*emit)(qmodel_t *, const vec3_t, int, const hwcl_impact_chunk_t *));
extern void HWCL_LaunchImpactChunk (hwcl_explosion_t *ex, const vec3_t pos, double now,
		const hwcl_impact_chunk_t *plan, int (*draw)(void));

static void HWCL_EmitImpactChunk (qmodel_t *model, const vec3_t pos, int material,
		const hwcl_impact_chunk_t *plan)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_LaunchImpactChunk (ex, pos, cl.time, plan, rand);
	ex->frameFunc = HWCL_ChunkThink;
	ex->data = material;
}

static void HWCL_ImpactChunks (const vec3_t pos, int material, int shatter, int count)
{
	Host_Propagate (HWCL_TryImpactChunks (pos, material, shatter, count,
			HWCL_TryEffectModel, HWCL_EmitImpactChunk));
}

_Static_assert (HWM_SM_EXPLD == 1 && HWM_GHOST == 46 && HWM_BONESHRD == 47, "cl_tent.rs bone models");
extern int HWCL_TryReadBoneHit (int type, int (*point)(vec3_t),
		int (*byte_read)(void), int (*draw)(void), void (*impact)(int, vec3_t, int),
		int (*resolve)(int, qmodel_t **),
		void (*emit)(qmodel_t *, int, const vec3_t, const vec3_t, const vec3_t),
		int (*sound)(int, int, vec3_t));
extern void HWCL_LaunchBonePiece (hwcl_explosion_t *ex, const vec3_t pos, const vec3_t direction,
		double now, int frames, int id, const vec3_t velocity, int (*draw)(void));

/* remove tent if not in open air */
static void HWCL_CheckSpaceThink (hwcl_explosion_t *ex)
{
	if (!HWCL_TEntEmpty (ex->origin))
		ex->endTime = ex->startTime;
}

static void HWCL_EmitBonePiece (qmodel_t *model, int id, const vec3_t pos,
		const vec3_t direction, const vec3_t velocity)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	if (id == HWM_SM_EXPLD)
		HWCL_ImpactSprite (ex, pos, direction, cl.time, model->numframes);
	else
	{
		if (id == HWM_BONESHRD)
			ex->frameFunc = HWCL_CheckSpaceThink;
		HWCL_LaunchBonePiece (ex, pos, direction, cl.time, model->numframes, id, velocity, rand);
	}
	ex->data = 250;
}

extern int HWCL_TryMeteorWave (hwcl_explosion_t *emitter, double now, double dt, int (*draw)(void),
		int (*resolve)(int, qmodel_t **), void (*emit)(hwcl_explosion_t *, qmodel_t *, const void *));
extern int HWCL_MeteorImpact (hwcl_explosion_t *ex, float *distance, double dt,
		int (*empty)(vec3_t));
static int HWCL_FallingMeteorSprites (const vec3_t pos, int count);

static int HWCL_MeteorEmpty (vec3_t point)
{
	return HWCL_TEntEmpty (point);
}

static void HWCL_MeteorBlastThink (hwcl_explosion_t *ex)
{
	int count, status;

	R_RocketTrail (ex->oldorg, ex->origin, rt_fireball);

	count = HWCL_MeteorImpact (ex, &ex->data, host_frametime, HWCL_MeteorEmpty);
	if (!count)
		return;

	status = HWCL_FallingMeteorSprites (ex->origin, count);
	if (status)
	{
		Host_Propagate (status);
		return;
	}
	HWCL_PlayEffectSound (HWTE_METEOR_CRUSH, 0, ex->origin);

	ex->model = NULL;
	ex->endTime = cl.time;
}

static void HWCL_EmitMeteor (hwcl_explosion_t *emitter, qmodel_t *model, const void *motion)
{
	/* A recycled emitter has zero origin and travel distance. */
	hwcl_explosion_t *meteor = HWCL_AllocExplosion ();
	memcpy (meteor, motion, offsetof(hwcl_explosion_t, model));
	meteor->model = model;
	meteor->frameFunc = HWCL_MeteorBlastThink;
	if (meteor != emitter)
	{
		meteor->origin[0] += emitter->origin[0];
		meteor->origin[1] += emitter->origin[1];
		meteor->origin[2] = emitter->origin[2];
		meteor->data = emitter->data;
	}
}

static void HWCL_MeteorCrushSpawnThink (hwcl_explosion_t *ex)
{
	Host_Propagate (HWCL_TryMeteorWave (ex, cl.time, host_frametime, rand,
			HWCL_TryEffectModel, HWCL_EmitMeteor));
}

_Static_assert (rt_blood == 2 && rt_vorpal == 11 && MLS_ABSLIGHT == 7,
		"cl_tent.rs projectile trail updates");
_Static_assert (HWTE_PURIFY2_MISSILE == 71 && HWTE_SWORD_SHOT == 72 && HWTE_METEOR == 74 &&
		HWTE_MEGAMETEOR == 76 && HWTE_ACID_BALL_FLY == 79 && HWTE_ACID_BLOB_FLY == 80 &&
		rt_smoke == 1 && rt_acidball == 16 && HWEX_ROTATE == 1 && HWEX_COLLIDE == 2 &&
		HWEX_STILL_FRAME == 4 && DRF_TRANSLUCENT == 128, "cl_tent.rs shot launch styles");
extern int HWCL_InitShot (hwcl_explosion_t *ex, int type, double now, float *data);
extern void HWCL_StepShot (hwcl_explosion_t *ex, int trail, float *data, double now, double dt);

static void HWCL_UpdateShot (hwcl_explosion_t *ex)
{
	/* Both endpoints include the muzzle slide until this callback returns. */
	R_RocketTrail (ex->oldorg, ex->origin, ex->trail);
	if (ex->trail == rt_blood || ex->trail == rt_vorpal)
		HWCL_StepShot (ex, ex->trail, &ex->data, cl.time, host_frametime);
}

_Static_assert (HWM_WHTSMK1 == 5 && HWM_REDSMK1 == 6 && HWS_RAVENDIE == 8 && HWS_RAVENGO == 9,
		"cl_tent.rs raven smoke and sounds");
extern int HWCL_TryReadRavenSmoke (int dying, double now, double lifetime, int (*point)(vec3_t),
		int (*resolve)(int, qmodel_t **),
		void (*emit)(qmodel_t *, const vec3_t, const vec3_t, double, double),
		int (*sound)(int, vec3_t));

static int HWCL_RavenSound (int id, vec3_t pos)
{
	return HWCL_TryTEntSound (1, hwcl_tent_sfx[id], pos);
}

static void HWCL_EmitRavenSmoke (qmodel_t *model, const vec3_t pos, const vec3_t velocity,
		double start, double end)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	VectorCopy (pos, ex->origin);
	VectorCopy (velocity, ex->velocity);
	ex->startTime = start;
	ex->endTime = end;
}

_Static_assert (MLS_ABSLIGHT == 7, "cl_tent.rs lit sprites");
extern void HWCL_PurifySprite (hwcl_explosion_t *ex, double now, int frames);
_Static_assert (HWM_GEN_EXPL == 0 && HWM_SM_EXPLD == 1 && HWM_BG_EXPLD == 2,
		"cl_tent.rs line explosion model slots");
extern void HWCL_ExplosionLine (const vec3_t start, const vec3_t end,
		float (*normalize)(vec3_t), int (*draw)(void), void (*emit)(int, const vec3_t, float));
extern void HWCL_LineSprite (const vec3_t position, float ratio, hwcl_explosion_t *ex,
		double now, int frames, int (*draw)(void), double unit);

static void HWCL_EmitLineSprite (int model, const vec3_t position, float ratio)
{
	hwcl_explosion_t *ex = HWCL_NewExplosion (model);
	if (ex)
		HWCL_LineSprite (position, ratio, ex, cl.time, ex->model->numframes, rand, 1.0 / RAND_MAX);
}

static int HWCL_TryLitImpact (int id, const vec3_t pos)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (id, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	VectorCopy (pos, ex->origin);
	HWCL_PurifySprite (ex, cl.time, ex->model->numframes);
	return 0;
}

_Static_assert (HWM_RING == 78 && HWM_MUZZLE1 == 83, "cl_tent.rs trail models");
extern int HWCL_TryTrailSprite (hwcl_explosion_t *shot, int trail, double now, double dt,
		int (*draw)(void), int (*resolve)(int, qmodel_t **),
		void (*emit)(hwcl_explosion_t *, qmodel_t *, double, int));
_Static_assert (rt_purify == 19 && HWANIM_SMOKE_RING == 7 && HWEX_STILL_FRAME == 4 &&
		(DRF_TRANSLUCENT | SCALE_ORIGIN_CENTER) == 128, "cl_tent.rs trail sprites");
extern void HWCL_InitTrailSprite (hwcl_explosion_t *sprite, double now, int ring);

static void HWCL_EmitTrailSprite (hwcl_explosion_t *shot, qmodel_t *model, double now, int ring)
{
	hwcl_explosion_t *sprite = HWCL_AllocExplosion ();
	sprite->model = model;
	/* Allocate first: a full pool may have just cleared the shot itself. */
	VectorCopy (shot->origin, sprite->origin);
	VectorCopy (shot->angles, sprite->angles);
	HWCL_InitTrailSprite (sprite, now, ring);
}

static void HWCL_UpdateSpriteShot (hwcl_explosion_t *shot)
{
	R_RocketTrail (shot->oldorg, shot->origin, shot->trail);
	Host_Propagate (HWCL_TryTrailSprite (shot, shot->trail, cl.time, host_frametime,
			rand, HWCL_TryEffectModel, HWCL_EmitTrailSprite));
}

_Static_assert (HWTE_TELEPORT_LINGER == 59 && HWM_BSPARK == 63 && HWM_NULL == 65,
		"cl_tent.rs emitter models");
extern int HWCL_TryReadEmitter (int type, int (*point)(vec3_t), int (*distance)(void),
		float (*duration)(void), int (*read_ok)(void),
		int (*spawn)(int, const vec3_t, float), int (*explode)(vec3_t));
extern float HWCL_InitEmitter (hwcl_explosion_t *ex, const vec3_t pos, double now,
		int meteor, float parameter);
extern void HWCL_LaunchPuff (hwcl_explosion_t *ex, double now, int (*draw)(void), double unit, int reused,
		void (*sincos_rad)(float, float *, float *));
extern void HWCL_StepPuff (hwcl_explosion_t *ex, int (*draw)(void), double unit, float (*normalize)(vec3_t));
extern int HWCL_TryTeleportPuff (hwcl_explosion_t *parent, double now, double dt, double end,
		void (*stop)(hwcl_explosion_t *), int (*emit)(hwcl_explosion_t *));
extern void HWCL_ReschedulePuff (hwcl_explosion_t *ex, double now);

static void HWCL_TelPuffMove (hwcl_explosion_t *ex)
{
	HWCL_StepPuff (ex, rand, 1.0 / RAND_MAX, HWCL_NormalizeFast);
	R_RocketTrail (ex->oldorg, ex->origin, rt_magicmissile);
}

static void HWCL_StopPuffs (hwcl_explosion_t *parent)
{
	parent->frameFunc = NULL;
}

static int HWCL_EmitPuff (hwcl_explosion_t *parent)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (HWM_SM_BLUE, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *puff = HWCL_AllocExplosion ();
	puff->model = model;
	VectorCopy (parent->origin, puff->origin);
	HWCL_LaunchPuff (puff, cl.time, rand, 1.0 / RAND_MAX, puff == parent, q_sincosrad);
	puff->frameFunc = HWCL_TelPuffMove;
	return 0;
}

static void HWCL_TelEffectUpdate (hwcl_explosion_t *ex)
{
	int status = HWCL_TryTeleportPuff (ex, cl.time, host_frametime, ex->endTime,
			HWCL_StopPuffs, HWCL_EmitPuff);
	if (status)
	{
		Host_Propagate (status);
		return;
	}

	/* Allocation can replace the emitter; schedule the surviving slot. */
	HWCL_ReschedulePuff (ex, cl.time);
}

/* ------------------------------------------------------------------ */
/* effects                                                             */
/* ------------------------------------------------------------------ */

static int HWCL_EmitterReadOK (void)
{
	return !msg_badread;
}

static int HWCL_SpawnEmitter (int id, const vec3_t pos, float parameter)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (id, &model);
	if (status || !model)
		return status;
	int meteor = id == HWM_NULL;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	ex->data = HWCL_InitEmitter (ex, pos, cl.time, meteor, parameter);
	ex->frameFunc = meteor ? HWCL_MeteorCrushSpawnThink : HWCL_TelEffectUpdate;
	return 0;
}

static int HWCL_MeteorSound (vec3_t pos)
{
	return HWCL_TryTEntSound (0, hwcl_tent_sfx[HWS_EXPLODE], pos);
}

extern int HWCL_TryReadChunks (int volume, int (*point)(vec3_t), int (*byte_read)(void),
		int (*emit)(const vec3_t, const vec3_t, int, int, int, int));

/* Model offsets are relative to the contiguous debris range in the cache. */
extern int HWCL_LaunchChunk (hwcl_explosion_t *ex, const vec3_t pos, const vec3_t source, int count,
		int volume_scale, double unit, int material, double now, int (*draw)(void));

/* Both gibs and chunks draw the model last. Missing pieces consume all
 * launch draws but must not evict a live explosion. */
static int HWCL_TryPlaceDebris (const void *motion, int model, int material)
{
	qmodel_t *mod = NULL;
	int status = HWCL_TryEffectModel (HWM_SPLNTER1 + model, &mod);
	if (status || !mod)
		return status;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	memcpy (ex, motion, offsetof(hwcl_explosion_t, model));
	ex->model = mod;
	ex->frameFunc = HWCL_ChunkThink;
	ex->data = material;
	return 0;
}

static int HWCL_PlaceGib (const void *motion, int model)
{
	return HWCL_TryPlaceDebris (motion, model, THINGTYPE_FLESH);
}

/* TE_CHUNK (directed) and TE_CHUNK2 (volume based).  For CHUNK2 `vel' is
 * the broken object's size and `pos' its absmin. */
static int HWCL_EmitChunk (const vec3_t pos, const vec3_t vel, int chType, int cnt, int scale, int index)
{
#ifdef GLQUAKE
	if (!index && chType == THINGTYPE_FLESH)
	{
		if (scale)
		{
			vec3_t centre;
			VectorMA (pos, 0.5f, vel, centre);
			R_AddDecal (centre, DECAL_BLOOD);
		}
		else
			R_AddDecal (pos, DECAL_BLOOD);
	}
#else
	(void)index;
#endif
	hwcl_explosion_t piece = {0};
	int model = HWCL_LaunchChunk (&piece, pos, vel, cnt, scale, 1.0 / RAND_MAX,
			chType, cl.time, rand);
	return HWCL_TryPlaceDebris (&piece, model, chType);
}

extern void HWCL_BurstBolts (int ent, const vec3_t pos, int (*draw)(void),
		int (*emit)(int, int, const vec3_t, const vec3_t),
		void (*radial)(float, float, float, vec3_t));

static int HWCL_EmitBurstBolt (int ent, int tag, const vec3_t source, const vec3_t dest)
{
	return HWCL_TEntStream (HWBEAM_BURST, ent, tag, source, dest, NULL);
}

static void HWCL_LightningBurst (int type, int ent, vec3_t pos)
{
	HWCL_PlayEffectSound (type, 0, pos);
	HWCL_BurstBolts (ent, pos, rand, HWCL_EmitBurstBolt,
			type == HWTE_LIGHTNINGEXPLODE ? HWCL_TEntDirection : NULL);
}

_Static_assert (HWANIM_NONE == 0 && HWANIM_SWORD == 3 && HWANIM_ZAP == 4 &&
		HWANIM_FIREBALL == 5 && HWANIM_SUNBALL == 6 && HWEX_ROTATE == 1 &&
		(MLS_ABSLIGHT | SCALE_TYPE_UNIFORM | SCALE_ORIGIN_CENTER) == 7,
		"cl_tent.rs spell impact layers");
_Static_assert (HWTE_SWORD_EXPLOSION == 50 && HWTE_FIREBALL == 54 &&
		HWTE_SUNSTAFF_POWER == 55 && HWTE_CHAINLIGHTNING == 81 && HWM_VORPSHOK == 52 &&
		HWM_BLAST == 56 && HWM_STSUNSF3 == 59, "cl_tent.rs spell models");
extern int HWCL_TrySpellLayers (int type, const vec3_t pos, int (*emit)(int, int, const vec3_t));
extern void HWCL_InitSpellLayer (hwcl_explosion_t *ex, const vec3_t pos, double now,
		int animation, int (*draw)(void));

static int HWCL_EmitSpellLayer (int id, int animation, const vec3_t pos)
{
	qmodel_t *model = NULL;
	int status = HWCL_TryEffectModel (id, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_InitSpellLayer (ex, pos, cl.time, animation, rand);
	return 0;
}

static void HWCL_SpellLayers (int type, const vec3_t pos)
{
	Host_Propagate (HWCL_TrySpellLayers (type, pos, HWCL_EmitSpellLayer));
}

_Static_assert (HWTE_METEOR_CRUSH == 61, "cl_tent.rs falling meteor burst");
_Static_assert (HWM_GEN_EXPL == 0 && HWM_SM_EXPLD == 1 && HWM_BG_EXPLD == 2 &&
		HWM_XPSPBLUE == 54 && HWM_SPARK0 == 55 && HWM_AXPLSN_1 == 66 &&
		HWM_AXPLSN_2 == 67 && HWM_AXPLSN_5 == 68, "cl_tent.rs burst model slots");
typedef struct { vec3_t origin; float spread; int model, flags; } hwcl_burst_t;
extern int HWCL_TryBurstSprites (int type, const vec3_t pos, int count, int full,
		int (*draw)(void), int (*emit)(int, const vec3_t, hwcl_burst_t *));
extern void HWCL_InitBlastSprite (hwcl_explosion_t *ex, const hwcl_burst_t *burst,
		const vec3_t pos, int type, double now, int frames, int (*draw)(void));

static int HWCL_EmitBurstSprite (int type, const vec3_t pos, hwcl_burst_t *burst)
{
	qmodel_t *model = NULL;
	VectorAdd (pos, burst->origin, burst->origin);
	int status = HWCL_TryEffectModel (burst->model, &model);
	if (status || !model)
		return status;
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	/* A recycled meteor becomes its own centre and starts at zero velocity. */
	const float *centre = pos == ex->origin ? burst->origin : pos;
	HWCL_InitBlastSprite (ex, burst, centre, type, cl.time, model->numframes, rand);
	return 0;
}

static int HWCL_FallingMeteorSprites (const vec3_t pos, int count)
{
	return HWCL_TryBurstSprites (HWTE_METEOR_CRUSH, pos, count, 1, rand, HWCL_EmitBurstSprite);
}

static void HWCL_SpellImpact (int type, vec3_t pos)
{
	HWCL_SpellLayers (type, pos);
	HWCL_TEntSound (HWS_FIREBALL, pos);
}

_Static_assert (HWM_XPLOD29 == 61, "cl_tent.rs Purify flash");
extern int HWCL_TryBlastImpact (int type, vec3_t pos, double dt, int (*draw)(void),
		int (*lit)(int, const vec3_t), int (*resolve)(int, qmodel_t **),
		void (*chunk)(qmodel_t *, const vec3_t, int, const hwcl_impact_chunk_t *),
		int (*sprite)(int, const vec3_t, hwcl_burst_t *), int (*sound)(int, vec3_t));

static void HWCL_PurifyTrail (vec3_t start, vec3_t end)
{
#ifdef GLQUAKE
	R_AddDecal (end, DECAL_SCORCH);
#endif
	R_RocketTrail (start, end, rt_purify);
}

static void HWCL_BlastImpact (int type, vec3_t pos)
{
	Host_Propagate (HWCL_TryBlastImpact (type, pos, host_frametime, rand, HWCL_TryLitImpact,
			HWCL_TryEffectModel, HWCL_EmitImpactChunk, HWCL_EmitBurstSprite, HWCL_TryPlaySound));
}

/* For blasts whose final field is their origin. One mark at the centre,
 * independent of how many sprites this frame's budget allows. */
static qboolean HWCL_ReadBlastOrigin (vec3_t pos)
{
	HWCL_ReadCoords (pos);
	if (msg_badread)
		return false;
#ifdef GLQUAKE
	R_AddDecal (pos, DECAL_SCORCH);
#endif
	return true;
}

_Static_assert (HWTE_DRILLA_EXPLODE == 47 && HWTE_BIGGRENADE == 33 && HWTE_AXE_BOUNCE == 51 &&
		HWM_SPARK == 53 && HWS_AXEBOUNCE == 18 && HWS_EXPLODE == 4, "cl_tent.rs point impacts");
extern int HWCL_TryPointImpact (int type, vec3_t pos, int *sound, int (*point)(vec3_t),
		void (*mark)(int, vec3_t), int (*lit)(int, const vec3_t),
		int (*resolve)(int, qmodel_t **), void (*emit)(qmodel_t *, const vec3_t, int));

static void HWCL_MarkPointImpact (int type, vec3_t pos)
{
#ifdef GLQUAKE
	R_AddDecal (pos, type == HWTE_AXE_BOUNCE ? DECAL_IMPACT : DECAL_SCORCH);
#endif
	if (type == HWTE_BIGGRENADE)
		R_RunParticleEffect (pos, pos, 225, 1024);
}

static void HWCL_EmitPointImpact (qmodel_t *model, const vec3_t pos, int grenade_size)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_ImpactSprite (ex, pos, NULL, cl.time, model->numframes);
	if (grenade_size)
	{
		ex->frameFunc = HWCL_MultiGrenadeThink;
		ex->data = grenade_size;
	}
}

static int HWCL_FlameEmpty (vec3_t point)
{
	return HWCL_TEntEmpty (point);
}

extern void HWCL_GroundFlame (vec3_t point, int (*empty)(vec3_t));

extern void HWCL_FlameImpacts (qmodel_t *model, const vec3_t pos, double now, double dt, int frames,
		int (*draw)(void), void (*emit)(qmodel_t *, const vec3_t, double, double));

static void HWCL_EmitFlameImpact (qmodel_t *model, const vec3_t pos, double start, double end)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	VectorCopy (pos, ex->origin);
	ex->startTime = start;
	ex->endTime = end;
}

_Static_assert (HWM_FIREWAL1 == 69 && HWM_FIREWAL4 == 70 && HWM_FIREWAL5 == 71 &&
		HWM_FLAMESTR == 72, "cl_tent.rs flame model slots");
typedef struct { vec3_t origin, velocity; int model; } hwcl_flame_launch_t;
extern void HWCL_PlaceFlame (hwcl_explosion_t *ex, const hwcl_flame_launch_t *launch,
		double now, int frames, int step, int (*empty)(vec3_t), int (*draw)(void));
typedef struct { vec3_t right, up; int server_time; } hwcl_flame_basis_t;
extern void HWCL_EmitFlames (const vec3_t origin, const vec3_t delta, int count,
		const hwcl_flame_basis_t *basis, int (*draw)(void), void (*sincos_rad)(float, float *, float *),
		void (*emit)(const hwcl_flame_launch_t *, int));

static void HWCL_EmitFlame (const hwcl_flame_launch_t *launch, int step)
{
	hwcl_explosion_t *ex = HWCL_NewExplosion (launch->model);
	if (ex)
		HWCL_PlaceFlame (ex, launch, cl.time, ex->model->numframes, step, HWCL_FlameEmpty, rand);
}

/* Everything with a fixed payload.  Reads exactly the fields the original
 * CL_ParseTEnt read, in its order, and draws only when the read was good.
 * The caller holds this to hwte_fixed_size[] byte for byte. */
extern void HWCL_ProjectileLight (dlight_t *light, const vec3_t origin, double now,
		int (*flame_draw)(void));

static hwcl_explosion_t *HWCL_EmitShot (int type, const vec3_t pos, const hwcl_flight_t *flight,
		qmodel_t *model, int layer_or_scale, hwcl_explosion_t *core)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosion ();
	ex->model = model;
	HWCL_InitFlyer (ex, pos, flight, cl.time);
	if (type == HWTE_BLOODRAIN)
	{
		ex->scale = layer_or_scale;
		ex->exflags |= HWEX_COLLIDE;
		ex->trail = rt_blood;
		ex->frameFunc = HWCL_UpdateShot;
	}
	else if (type == HWTE_AXE || type == HWTE_ICESHOT)
	{
		int layer = layer_or_scale;
		HWCL_InitShotLayer (ex, type == HWTE_ICESHOT, layer, ex == core);
		if (type == HWTE_ICESHOT && !layer)
		{
			ex->trail = rt_ice;
			ex->frameFunc = HWCL_UpdateShot;
		}
	}
	else
	{
		ex->trail = HWCL_InitShot (ex, type, cl.time, &ex->data);
		if (type == HWTE_PURIFY2_MISSILE || type == HWTE_ACID_BLOB_FLY)
			ex->frameFunc = HWCL_UpdateSpriteShot;
		else if (ex->trail)
			ex->frameFunc = HWCL_UpdateShot;
	}
	HWCL_TEntMuzzle (type, ex);
	return ex;
}

static void HWCL_TEntEffect (int type)
{
	hwcl_explosion_t	*ex;
	vec3_t	pos, vel, org;
	int	cnt, ent;

	switch (type)
	{
	case HWTE_DRILLA_EXPLODE:
	case HWTE_BIGGRENADE:
	case HWTE_AXE_BOUNCE:
	{
		int sound = -1;
		vec3_t hit = {0};
		int status = HWCL_TryPointImpact (type, hit, &sound, HWCL_ReadTEntPoint,
				HWCL_MarkPointImpact, HWCL_TryLitImpact, HWCL_TryEffectModel, HWCL_EmitPointImpact);
		if (status)
			Host_Propagate (status);
		else if (sound >= 0)
			HWCL_TEntSound (sound, hit);
		return;
	}

	case HWTE_CHUNK:
	case HWTE_CHUNK2:
		Host_Propagate (HWCL_TryReadChunks (type == HWTE_CHUNK2, HWCL_ReadTEntPoint,
				MSG_ReadByte, HWCL_EmitChunk));
		return;

	case HWTE_XBOWHIT:
		Host_Propagate (HWCL_TryReadCrossbowHit (HWCL_ReadTEntPoint, MSG_ReadByte,
#ifdef GLQUAKE
				HWCL_AddProjectileDecal,
#else
				NULL,
#endif
				HWCL_TEntVecToAngles, HWCL_EmitCrossbowHit));
		return;

	case HWTE_HWBONEPOWER:
	case HWTE_HWBONERIC:
		Host_Propagate (HWCL_TryReadBoneHit (type, HWCL_ReadTEntPoint, MSG_ReadByte,
				rand, HWCL_BoneImpact, HWCL_TryEffectModel, HWCL_EmitBonePiece, HWCL_TrySoundChan));
		return;

	case HWTE_HWRAVENDIE:
	case HWTE_HWRAVENEXPLODE:
		Host_Propagate (HWCL_TryReadRavenSmoke (type == HWTE_HWRAVENDIE, cl.time, HX_FRAME_TIME * 10,
				HWCL_ReadTEntPoint, HWCL_TryEffectModel, HWCL_EmitRavenSmoke, HWCL_RavenSound));
		return;

	case HWTE_HWBONEPOWER2:
	case HWTE_ICEHIT:
	{
		vec3_t hit = {0};
		int variant = HWCL_ReadHitVariant (type, hit, HWCL_ReadTEntPoint, MSG_ReadByte);
		if (variant < 0)
			return;
#ifdef GLQUAKE
		HWCL_AddProjectileDecal (hit, type, variant, 0);
#endif
		if (type == HWTE_HWBONEPOWER2)
		{
			HWCL_NewImpactSprite (HWM_WHTSMK1, hit, NULL);
			HWCL_PlayEffectSound (type, variant, hit);
			HWCL_BoneImpact (type, hit, 0);
			return;
		}
		if (variant)
			HWCL_ImpactChunks (hit, THINGTYPE_ICE, variant == 2,
					HWCL_BlastBudget (type, host_frametime).before);
		else
		{
			vec3_t	dmin = {-10, -10, -10};
			vec3_t	dmax = {10, 10, 10};
			R_ColoredParticleExplosion (hit, 14, 10, 10);
			R_RunParticleEffect2 (hit, dmin, dmax, 145, pt_explode, 14);
		}
		HWCL_NewImpactSprite (HWM_ICEHIT, hit, NULL);
		HWCL_PlayEffectSound (type, variant, hit);
		return;
	}

	case HWTE_ICESTORM:
		ent = MSG_ReadShort ();
		if (msg_badread || !HWCL_TEntEntityOrigin (ent, org))
			return;
		Host_Propagate (HWCL_TryStorm (ent, org, &hwcl_ice_sound_time, host_frametime,
				HWCL_StormSound, rand, HWCL_TryEffectModel, HWCL_SubmitBeam));
		return;

	case HWTE_HWMISSILEFLASH:
	{
		HWCL_ReadCoords (pos);
		float pitch = MSG_ReadCoord ();
		float yaw = MSG_ReadCoord ();
		if (msg_badread)
			return;
		/* Only the roll is consumed when the model is missing. */
		int roll = rand ();
		ex = HWCL_NewExplosion (HWM_HANDFX);
		if (ex)
			HWCL_MissileFlash (ex, pos, cl.time, pitch, yaw, roll, rand);
		return;
	}

	case HWTE_LIGHTNING_HAMMER:
		ent = MSG_ReadShort ();
		if (msg_badread || !HWCL_TEntEntityOrigin (ent, org))
			return;
		HWCL_LightningBurst (type, ent, org);
		return;

	case HWTE_HWTELEPORT:
		HWCL_ReadCoords (pos);
		cnt = MSG_ReadShort ();		/* skin# */
		if (msg_badread)
			return;
		Host_Propagate (HWCL_TryTeleport (pos, cl.time, cnt, rand, HWCL_TryPlaySound,
				HWCL_TryEffectModel, HWCL_EmitTeleportFlash, q_sincosdeg, HWCL_EmitTeleportSmoke));
		return;

	case HWTE_SWORD_EXPLOSION:
		HWCL_ReadCoords (pos);
		ent = MSG_ReadShort ();
		if (msg_badread)
			return;
#ifdef GLQUAKE
		R_AddDecal (pos, DECAL_SCORCH);
#endif
		if (HWCL_TEntEntityOrigin (ent, org))
			HWCL_LightningBurst (type, ent, pos);
		HWCL_SpellLayers (type, pos);
		HWCL_TEntSound (HWS_EXPLODE, pos);
		return;

	case HWTE_METEORHIT:
	case HWTE_AXE_EXPLODE:
	case HWTE_TIME_BOMB:
	case HWTE_PURIFY2_EXPLODE:
	case HWTE_ACIDBLOB:
		if (!HWCL_ReadBlastOrigin (pos))
			return;
		HWCL_BlastImpact (type, pos);
		return;

	case HWTE_FIREBALL:
		if (!HWCL_ReadBlastOrigin (pos))
			return;
		HWCL_SpellImpact (type, pos);
		return;

	case HWTE_SUNSTAFF_POWER:
		ent = MSG_ReadShort ();
		HWCL_ReadCoords (vel);
		HWCL_ReadCoords (pos);
		if (msg_badread)
			return;
		HWCL_SpellImpact (type, pos);
		if (HWCL_TEntEntityOrigin (ent, org))
		{
			HWCL_TEntSound (HWS_SUNSTAFF, org);
			/* Drawn by Hexen II's SUNSTAFF2 stream renderer
			 * (cl_stream.rs CL_UpdateTEnts): a straight run of models[0]
			 * with [2] and [3] at the end.  That LOOKS DIFFERENT from
			 * HexenWorld, whose renderer twisted two strands of [0]
			 * and [1] around the beam in a spiral that shrank over its
			 * 0.8 s life.  Streams stay Hexen II's to draw (#213). */
			HWCL_TEntStream (HWBEAM_POWER, ent, 0, vel, pos, NULL);
		}
		return;

	case HWTE_PLAYER_DEATH:
	{
		hwcl_directional_t d = HWCL_ReadDirectionalEffect (type, HWCL_ReadCoords, MSG_ReadByte, MSG_ReadShort);
		if (msg_badread)
			return;
#ifdef GLQUAKE
		R_AddDecal (d.origin, DECAL_BLOOD);
#endif

		int status = HWCL_TryGibs (&d, cl.time, host_frametime, rand, HWCL_TEntDirection, HWCL_PlaceGib);
		if (status)
		{
			Host_Propagate (status);
			return;
		}

		HWCL_PlayEffectSound (type, d.style, d.origin);
		return;
	}

	case HWTE_PURIFY1_EFFECT:
	{
		hwcl_directional_t d = HWCL_ReadDirectionalEffect (type, HWCL_ReadCoords, MSG_ReadByte, MSG_ReadShort);
		if (msg_badread)
			return;
		Host_Propagate (HWCL_TryPurifyImpact (&d, HWCL_TEntDirection, HWCL_PurifyTrail,
				HWCL_TryPlaySound, HWCL_TryLitImpact));
		return;
	}

	case HWTE_METEOR_CRUSH:
	case HWTE_TELEPORT_LINGER:
		Host_Propagate (HWCL_TryReadEmitter (type, HWCL_ReadTEntPoint, MSG_ReadLong,
				MSG_ReadCoord, HWCL_EmitterReadOK, HWCL_SpawnEmitter, HWCL_MeteorSound));
		return;

	case HWTE_LINE_EXPLOSION:
	{
		vec3_t endPos;

		HWCL_ReadCoords (pos);
		HWCL_ReadCoords (endPos);
		if (msg_badread)
			return;
		HWCL_ExplosionLine (pos, endPos, HWCL_NormalizeFast, rand, HWCL_EmitLineSprite);
		return;
	}

	case HWTE_ACIDBALL:
		HWCL_ReadCoords (pos);
		if (msg_badread)
			return;
#ifdef GLQUAKE
		R_AddDecal (pos, DECAL_IMPACT);
#endif
		HWCL_BlastImpact (type, pos);
		return;

	case HWTE_FIREWALL:
	case HWTE_POWERFLAME:
	{
		const int power = type == HWTE_POWERFLAME;
		hwcl_flame_basis_t basis;
		int travelAng, travelPitch, fireCounts;
		vec3_t angles = {0}, posAdd = {0};

		HWCL_ReadCoords (pos);
		travelAng = MSG_ReadByte ();
		travelPitch = MSG_ReadByte ();
		fireCounts = MSG_ReadByte ();
		if (power)
			basis.server_time = MSG_ReadLong ();
		if (msg_badread)
			return;
		HWCL_FlameStep (pos, travelAng, travelPitch, posAdd,
				power ? angles : NULL, HWCL_TEntDirection);
		if (power)
		{
			vec3_t forward;
			AngleVectors (angles, forward, basis.right, basis.up);
		}

		HWCL_ProjectileLight (CL_AllocDlight (0), pos, cl.time, rand);
		HWCL_EmitFlames (pos, posAdd, fireCounts, power ? &basis : NULL, rand, q_sincosrad, HWCL_EmitFlame);
		return;
	}

	case HWTE_FIREWALL_IMPACT:
	{
		qmodel_t *model = NULL;
		if (!HWCL_ReadBlastOrigin (pos))
			return;
		int status = HWCL_TryEffectModel (HWM_FBOOM, &model);
		if (status)
		{
			Host_Propagate (status);
			return;
		}
		if (model)
			HWCL_FlameImpacts (model, pos, cl.time, host_frametime, model->numframes, rand, HWCL_EmitFlameImpact);
		HWCL_TEntSound (HWS_FLAMEEND, pos);
		return;
	}

	case HWTE_BLOODRAIN:
	case HWTE_AXE:
	case HWTE_PURIFY2_MISSILE:
	case HWTE_SWORD_SHOT:
	case HWTE_ICESHOT:
	case HWTE_METEOR:
	case HWTE_MEGAMETEOR:
	case HWTE_ACID_BALL_FLY:
	case HWTE_ACID_BLOB_FLY:
	case HWTE_LIGHTNINGBALL:
	{
		hwcl_directional_t d = HWCL_ReadDirectionalEffect (type, HWCL_ReadCoords, MSG_ReadByte, MSG_ReadShort);
		if (msg_badread)
			return;

		if (type == HWTE_LIGHTNINGBALL)
			HWCL_ProjectileLight (CL_AllocDlight (0), d.origin, cl.time, NULL);
		Host_Propagate (HWCL_TryShot (type, &d, HWCL_TEntDirection, AngleVectors,
				HWCL_TryEffectModel, HWCL_EmitShot));
		return;
	}

	case HWTE_CUBEBEAM:
	{
		int	ent2;
		qboolean	have1, have2;
		vec3_t org2, source = {0}, dest = {0};

		ent = MSG_ReadShort ();
		ent2 = MSG_ReadShort ();
		if (msg_badread)
			return;
		have1 = HWCL_TEntEntityOrigin (ent, org);
		have2 = HWCL_TEntEntityOrigin (ent2, org2);
		if (!HWCL_CubeBeam (have1 ? org : NULL, have2 ? org2 : NULL, source, dest))
			return;
		HWCL_TEntSound (HWS_SUNSTAFF, source);
		HWCL_TEntSound (HWS_SUNHIT, dest);
		R_SunStaffTrail (dest, source);
		HWCL_TEntStream (HWBEAM_CUBE, ent, 0, source, dest, NULL);
		return;
	}

	case HWTE_LIGHTNINGEXPLODE:
		ent = MSG_ReadShort ();		/* the original looked it up and ignored it */
		if (!HWCL_ReadBlastOrigin (pos))
			return;
		HWCL_LightningBurst (type, ent, pos);
		return;
	}
}

static int HWCL_SunSegment (int ent, int tag, const vec3_t source, const vec3_t dest, vec3_t org)
{
	if (!tag && !HWCL_TEntEntityOrigin (ent, org))
		return 0;
	return HWCL_TEntStream (HWBEAM_SUN, ent, tag, source, dest, org);
}

static int HWCL_ChainSegment (int ent, int tag, const vec3_t source, const vec3_t dest, vec3_t org)
{
	(void)org;
	if (!HWCL_TEntStream (HWBEAM_CHAIN, ent, tag, source, dest, NULL))
		return 0;
	HWCL_SpellLayers (HWTE_CHAINLIGHTNING, dest);
	return 1;
}

/* ------------------------------------------------------------------ */
/* per frame                                                           */
/* ------------------------------------------------------------------ */

/* CL_UpdateExplosions.  From CL_ReadFromServer while HexenWorld is active,
 * after CL_RelinkEntities has reset the visedict list. */
void HWCL_UpdateTempEntities (void)
{
	int	i, f, fresh = 0, linked = 0;
	unsigned int	gen;
	hwcl_explosion_t	*ex;
	entity_t	*ent;
	qboolean	slid;
	vec3_t	real, drawn;

	if (!cl.worldmodel)
		return;

	for (i = 0, ex = hwcl_explosions; i < HWCL_MAX_EXPLOSIONS; i++, ex++)
	{
		if (!ex->model)
			continue;

		f = HWCL_StepExplosion (ex, cl.time, host_frametime, ex->model->numframes,
				ex->data, HWCL_TEntEmpty);
		if (f == HWFRAME_RETIRED)
		{
			ex->model = NULL;
			continue;
		}
		if (f == HWFRAME_DELAYED)
			continue;

		gen = hwcl_explosion_gen[i];
		/* cl_muzzle_hw (#574): a shot of ours sliding from the gun is
		 * drawn, and thinks (its trail, what it drops), where it is drawn;
		 * the real origin goes back before anything else can see it. */
		slid = CL_Muzzle_HWTEntSlide (i, gen, &hwcl_explosion_ents[i],
				ex->origin, ex->oldorg, real);
		if (ex->frameFunc)
			ex->frameFunc (ex);
		if (slid && hwcl_explosion_gen[i] == gen)
		{
			VectorCopy (ex->origin, drawn);
			VectorCopy (real, ex->origin);
		}

		/* The selected frame belongs to this generation's model. Think
		 * callbacks may delay or remove it; replacing the model requires
		 * a new allocation, which must not inherit the old frame. */
		if (hwcl_explosion_gen[i] != gen || ex->startTime > cl.time ||
				!ex->model)
			continue;

		if (cl_numvisedicts >= MAX_VISEDICTS)
			continue;

		/* The one place an explosion entity is written.  Cleared on
		 * this explosion's first draw, so nothing (alias lerp state
		 * included) carries over from the slot's previous tenant;
		 * after that every field is refilled each frame.  cl_muzzle_hw
		 * writes only the origin: before this, and again once the gun is
		 * placed (CL_Muzzle_ViewReady), never the model. */
		ent = &hwcl_explosion_ents[i];
		if (!ex->drawn)
			memset (ent, 0, sizeof(*ent));
		VectorCopy (slid ? drawn : ex->origin, ent->origin);
		VectorCopy (ex->angles, ent->angles);
		ent->model = ex->model;
		ent->frame = f;
		ent->skinnum = ex->skin;
		ent->drawflags = ex->flags;
		ent->abslight = (ex->flags & MLS_ABSLIGHT) ? ex->abslight : 0;
		ent->scale = ex->scale;
		ent->colormap = vid.colormap;
		cl_visedicts[cl_numvisedicts++] = ent;
		HWCL_TENT_LINKED (ent);

		linked++;
		if (!ex->drawn)
		{
			ex->drawn = true;
			fresh++;
		}
	}

	hwcl_tent_linked += fresh;
	if (fresh && developer.integer >= 2)
		Con_DPrintf ("HW tents: drew %d new, %d linked this frame\n",
				fresh, linked);
}
