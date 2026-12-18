/*
 * cl_muzzle.c -- your own new missiles drawn from the gun, GitHub #567
 *
 * Hexen II spawns every player missile at eye height, a few units in front of
 * the camera, so a shot appears to come out of your face while the gun is
 * drawn lower and to the side.  This draws each of your new missiles starting
 * at the view model's muzzle and slides the drawn position onto the missile's
 * real path over cl_muzzle_time.
 *
 * Purely cosmetic.  The server, the gamecode and the protocol stay vanilla, so
 * aim, collision and hit points do not change and any mod's progs work.  The
 * real missile was moved once (sv_muzzlespawn and the gamecode's MuzzleFix);
 * that was reverted in 4d848dbfd, because a ledge between the muzzle and the
 * camera then blocked shots the crosshair saw past.
 *
 * The drawn origin is written over entity_t.origin for the renderer, the
 * lights and the trail, and the real origin is put back before the next
 * frame's lerp (CL_Muzzle_BeginFrame), so previousorigin, currentorigin and
 * msg_origins never see the offset.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "cl_muzzle.h"
#include "cl_muzzle_math.h"
#include "cl_hw.h"

#if !defined(GLQUAKE)
/* r_main.c's; glquake.h declares the GL renderer's */
extern cvar_t	r_drawviewmodel, r_drawentities;
#endif

/* 0 draws your shots from the eye, as vanilla does; 1 from the weapon. */
cvar_t	cl_muzzle = {"cl_muzzle", "1", CVAR_ARCHIVE};
/* Seconds the drawn shot takes to slide from the muzzle onto its real path. */
cvar_t	cl_muzzle_time = {"cl_muzzle_time", "0.1", CVAR_ARCHIVE};
/* 1 prints every accept and reject decision, and the real and drawn origin of
 * every sliding shot on every frame.  The in-engine tests read these lines.
 * 2 does the same and, FOR TESTING ONLY, judges a local game as if its server
 * were remote, so the remote-server rules can be exercised without one. */
cvar_t	cl_muzzle_debug = {"cl_muzzle_debug", "0", CVAR_NONE};
/* 1 lets cl_muzzle draw your own shots from the weapon in HexenWorld too, for
 * the shots it can attribute there (cl_muzzle_math.h, #574).  0 leaves
 * HexenWorld exactly as without it. */
cvar_t	cl_muzzle_hw = {"cl_muzzle_hw", "0", CVAR_ARCHIVE};

COMPILE_TIME_ASSERT (mz_ce_boneshard, MZ_CE_BONESHARD == CE_BONESHARD);
COMPILE_TIME_ASSERT (mz_ce_boneball, MZ_CE_HW_BONEBALL == CE_HW_BONEBALL);
COMPILE_TIME_ASSERT (mz_ce_xbowshoot, MZ_CE_HW_XBOWSHOOT == CE_HW_XBOWSHOOT);
COMPILE_TIME_ASSERT (mz_ce_drilla, MZ_CE_HW_DRILLA == CE_HW_DRILLA);

/*
 * Muzzle points, keyed by view model: the retail model's tip in its fire
 * frame, in view space (forward, right, up from the model's origin; the .mdl's
 * +y is left, so right = -y).  They are the values the reverted gamecode
 * handed MuzzleFix (git show 64a986f66:gamecode/hc/h2/<file>.hc, which has
 * #583's spellbook casting hand, and 726f30d61:gamecode/hc/portals/<file>.hc
 * for the Demoness), read off the meshes by tools/muzzle_sheet.py.  Portals'
 * pak3 replaces several of the shared models, but their fire-frame tips are
 * unchanged (726f30d61).  A model with several entries fires from several
 * places; the one nearest the new missile is used.  A model with none gets no
 * slide: the melee weapons, the sunstaff's beam.  Nor does a mod's own mesh
 * under one of these names: the points are used only on the mesh they were
 * read off (mz_meshes, cl_muzzle_math.h), so a mod's gun shoots from the eye.
 */
typedef struct
{
	const char	*model;
	float		tip[3];
} mzpoint_t;

static const mzpoint_t mz_points[] =
{
	{"models/v_assgr.mdl",	{11, 19, -3}},		/* assgren.hc throw5 */
	{"models/axe.mdl",	{43, -4, -15}},		/* axe.hc 1stAxe15, tomed blade */
	{"models/spllbook.mdl",	{23, 7, -4}},		/* magicmis.hc mfire5, casting hand */
	{"models/spllbook.mdl",	{23, 11, -4}},		/* boner.hc fire3, casting hand */
	{"models/crossbow.mdl",	{34, 0, -11}},		/* crossbow.hc shoot2..shoot4 */
	{"models/icestaff.mdl",	{27, 0, -9}},		/* icemace.hc fire1a..fire5a */
	{"models/icestaff.mdl",	{20, 0, -10}},		/* icemace.hc power1 */
	{"models/meteor.mdl",	{18, 0, -8}},		/* meteor.hc Shoot1 */
	{"models/purifier.mdl",	{27, 0, -11}},		/* purifier.hc power2 */
	{"models/purifier.mdl",	{38, 8, -10}},		/* purifier.hc 1Rshot1 */
	{"models/purifier.mdl",	{38, -8, -10}},		/* purifier.hc 1Lshot1 */
	{"models/ravenstf.mdl",	{18, 0, -7}},		/* ravenstf.hc fire1, fire3 */
	{"models/scarabst.mdl",	{33, 0, -12}},		/* setstaff.hc scarab2 */
	{"models/scarabst.mdl",	{30, 0, -12}},		/* setstaff.hc build15 */
	{"models/vorpal.mdl",	{14, 10, -1}},		/* vorpal.hc 3rdSwd9 */
	{"models/warhamer.mdl",	{22, 2, -6}},		/* warhamer.hc Throw7 */
	{"models/sucwp1.mdl",	{33, -14, -15}},	/* portals bldrain.hc fire7, left hand */
	{"models/sucwp2.mdl",	{33, -15, -15}},	/* portals acidorb.hc acidon141, left hand */
	{"models/sucwp3.mdl",	{33, -18, -10}},	/* portals flameorb.hc fireon52, left hand */
	{"models/sucwp4.mdl",	{25, 0, -10}}		/* portals lightwp.hc fidle1, between the hands */
};
#define MZ_NUMPOINTS	(int)(sizeof(mz_points) / sizeof(mz_points[0]))
#define MZ_MAXPERMODEL	4

/* A new missile seldom lives in this pool more than cl_muzzle_time; a
 * spellbook volley is the most at once. */
#define MZ_MAX_SLIDES	64
/* Longest movechain followed from a shot to its attachments; the magic
 * missile's, two stars long, is the longest in the retail gamecode. */
#define MZ_MAX_CHAIN	8
/* The most missiles one effect carries: the tomed crossbow's bolts. */
#define MZ_MAXBOLTS	5

typedef enum
{
	MZ_FREE,
	MZ_PENDING,	/* an effect, judged after CL_UpdateEffects first moves it */
	MZ_SLIDING
} mzstate_t;

typedef struct
{
	mzstate_t	state;
	entity_t	*ent;		/* &cl_entities[num], or the effect's entity */
	int		num;		/* entity slot; 0 for an effect */
	int		effect;		/* cl.Effects index, or -1 */
	int		efftype;
	int		bolt;		/* HexenWorld crossbow: which bolt of the effect */
	qboolean	follower;	/* ... not the volley's first */
	int		tent;		/* HexenWorld temp entity: its explosion slot, or -1 */
	unsigned int	tentgen;	/* ... and that slot's allocation */
	int		group;		/* ... and the shot it is part of (MZ_HW_TEntJoins) */
	vec3_t		vel;		/* ... and the velocity it came with */
	int		pool;		/* HexenWorld pooled flyer: its track, or -1 */
	int		poolid;		/* ... and that track's id */
	qboolean	flown;		/* ... seen flying out along the view; or a
					 * packet entity's */
	qboolean	hwent;		/* HexenWorld packet entity, cl_muzzle_hw */
	int		parent;		/* attached: its shot's index, else -1 */
	const float	*tip;		/* the muzzle entry it left from; NULL attached */
	qboolean	provisional;	/* not yet seen flying out: kept undrawn */
	qboolean	started;	/* drawn, clock running */
	qboolean	drawn_valid;	/* drawn holds last frame's drawn origin */
	qboolean	fresh;		/* first drawn this frame: refit to the gun */
	qboolean	check;		/* debug: hold the first frame up to the gun */
	double		start;
	double		seen_mtime;	/* cl.mtime[0] when first seen */
	vec3_t		seen;		/* first-seen real origin */
	vec3_t		fwd;		/* the view's forward then */
	vec3_t		offset;
	vec3_t		eyeshift;	/* HexenWorld: camera now - the eye it left from */
	vec3_t		real;		/* the real origin, put back before the lerp */
	vec3_t		drawn;		/* what was written over it */
} mzslide_t;

static mzslide_t	mz_slides[MZ_MAX_SLIDES];
static int		mz_count;
static double		mz_attacktime = -1;
/* Per slot: the model it was last judged with and when, so one entity is
 * judged once however often the wire resends it (MZ_SAME_LIFE); and whether
 * svc_clear_edicts removed it since its last update. */
static qmodel_t		*mz_life_model[MAX_EDICTS];
static double		mz_life_time[MAX_EDICTS];
static qboolean		mz_removed[MAX_EDICTS];
/* HexenWorld, cl_muzzle_hw: the attack time the last slid shot took
 * (MZ_HW_AttackFresh), and the round trip measured off the netchan, each
 * outgoing sequence's send time against the ack that comes back for it. */
static double		mz_hw_consumed = -1;
static double		mz_hw_rtt = -1;
static mz_hwsent_t	mz_hw_ring[MZ_HW_RING];	/* and the camera, MZ_HW_FiringEye */
static int		mz_hw_lastack = -1;
/* The temp-entity shot the last part started, for MZ_HW_TEntJoins. */
static int		mz_hw_tegroup;
static int		mz_hw_tetype = -1;
static double		mz_hw_tetime = -1;
static vec3_t		mz_hw_teorg;
/* The pooled flyers (cl_hw_projectiles.inc): one track per missile, followed
 * from one server message's pool to the next (MZ_HW_PoolUpdate); the
 * current pool's entries' tracks; the entity a new one is judged on, before
 * it is first drawn; and the pooled shot the last new entry started, for
 * MZ_HW_PoolJoins. */
static mz_track_t	mz_pool[MZ_HW_POOL_TRACKS];
static int		mz_pool_nextid;
static int		mz_pool_of[MZ_HW_POOL_ENTRIES];
static int		mz_pool_n;
static double		mz_pool_offset;	/* MZ_HW_PoolClock's */
static entity_t		mz_pool_ents[MZ_HW_POOL_TRACKS];
static int		mz_hw_pmtype = -1;
static double		mz_hw_pmtime = -1;
static vec3_t		mz_hw_pmorg;


static void MZ_Free (mzslide_t *m)
{
	memset (m, 0, sizeof(*m));
	mz_count--;
}

/* A HexenWorld shot first seen up to a server tick or two out, and so
 * judged off the view axis: a pooled flyer or a packet entity. */
static qboolean MZ_FarFlyer (const mzslide_t *m)
{
	return m->pool >= 0 || m->hwent;
}

static mzslide_t *MZ_Find (const entity_t *ent)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].ent == ent)
			return &mz_slides[i];
	}
	return NULL;
}

static mzslide_t *MZ_Alloc (entity_t *ent, int num, int effect)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state == MZ_FREE)
		{
			mzslide_t	*m = &mz_slides[i];

			memset (m, 0, sizeof(*m));
			m->state = MZ_PENDING;
			m->ent = ent;
			m->num = num;
			m->effect = effect;
			m->parent = -1;
			m->tent = -1;
			m->pool = -1;
			mz_count++;
			return m;
		}
	}
	return NULL;
}

static const char *MZ_Name (const mzslide_t *m)
{
	return (m->tent >= 0) ? "tent" : (m->pool >= 0) ? "pool" : (m->effect >= 0) ? "effect" : "ent";
}

static int MZ_Id (const mzslide_t *m)
{
	return (m->tent >= 0) ? m->tent : (m->pool >= 0) ? m->poolid : (m->effect >= 0) ? m->effect : m->num;
}

/* Give up a slide: the real origin is drawn from here on. */
static void MZ_Drop (mzslide_t *m, const char *why)
{
	if (cl_muzzle_debug.integer)
		Con_Printf ("cl_muzzle: %s %d dropped: %s\n", MZ_Name (m), MZ_Id (m), why);
	if (m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))
		VectorCopy (m->real, m->ent->origin);
	MZ_Free (m);
}

#if defined(GLQUAKE)
typedef aliashdr_t mz_gunhdr_t;
#else
typedef newmdl_t mz_gunhdr_t;
#endif

static const mz_gunhdr_t *MZ_GunHeader (qmodel_t *mod)
{
	aliashdr_t	*hdr = (aliashdr_t *) Mod_Extradata (mod);

#if defined(GLQUAKE)
	return hdr;
#else
	return (const newmdl_t *) ((byte *) hdr + hdr->model);
#endif
}

/* Where the view model is drawn with tip, in world space and in the world's
 * projection: as of the last V_CalcRefdef.  False with no view model (a
 * weaponmodel cleared this tick: camera.hc, or a mod). */
static qboolean MZ_GunPoint (const float *tip, vec3_t out)
{
	entity_t	*gun = &cl.viewent;
	vec3_t		local, fwd, right, up;
	float		fovscale;

	if (!gun->model)
		return false;
	VectorCopy (tip, local);
	fovscale = V_GunFovScale ();
	local[1] *= fovscale;
	local[2] *= fovscale;
	if (gun->model->type == mod_alias)
	{
		vec3_t	offset;

		V_GunOffset (MZ_GunHeader (gun->model)->scale, fovscale, offset);
		local[0] += offset[0];
		local[1] -= offset[1];	/* muzzle tips use right, not model left */
		local[2] += offset[2];
	}
#if defined(GLQUAKE)
	MZ_EntityAxes (gun->angles, fwd, right, up);
#else
	{
		/* Software alias rotation negates pitch but preserves roll. */
		vec3_t	angles;

		VectorCopy (gun->angles, angles);
		angles[PITCH] = -angles[PITCH];
		AngleVectors (angles, fwd, right, up);
	}
#endif
	MZ_LocalToWorld (gun->origin, fwd, right, up, local, out);

	if (r_viewmodel_fov.value > 0 && r_refdef.vrect.height > 0)
	{
		vec3_t	eye;

		MZ_AngleVectors (r_refdef.viewangles, fwd, right, up);
		MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, out, eye);
#if defined(GLQUAKE)
		MZ_ViewmodelFovToWorld (eye, r_refdef.fov_x, r_refdef.fov_y,
					r_viewmodel_fov.value,
					(float)r_refdef.vrect.width / (float)r_refdef.vrect.height);
#else
		{
			float	side, height;

			R_GunProjectionScale (&side, &height);
			eye[1] *= side;
			eye[2] *= height;
		}
#endif
		MZ_LocalToWorld (r_refdef.vieworg, fwd, right, up, eye, out);
	}
	return true;
}

/* The gun in view is the retail mesh mz_points was measured on (mz_meshes).
 * False for a mod's mesh under the same name, and for anything not a .mdl
 * (an r_enhancedmodels substitute). */
static qboolean MZ_GunIsRetail (void)
{
	qmodel_t	*mod = cl.viewent.model;
	const mz_gunhdr_t	*hdr;

	if (!mod || mod->type != mod_alias)
		return false;
	hdr = MZ_GunHeader (mod);
#if defined(GLQUAKE)
	if (hdr->poseverttype != PV_QUAKE1)
		return false;
#endif
	return MZ_RetailMesh (mod->name, hdr->numtris, hdr->numframes,
			      hdr->scale, hdr->scale_origin) != 0;
}

/* The gun in view has muzzle entries by name, but is not the mesh they fit. */
static qboolean MZ_GunIsForeign (void)
{
	int	i;

	if (!cl.viewent.model || MZ_GunIsRetail ())
		return false;
	for (i = 0; i < MZ_NUMPOINTS; i++)
		if (!strcmp (mz_points[i].model, cl.viewent.model->name))
			return true;
	return false;
}

/* The muzzle of the gun in view nearest org, or false for a gun with none. */
static qboolean MZ_Muzzle (const vec3_t org, vec3_t muzzle, int *which, const float **tip)
{
	float		world[MZ_MAXPERMODEL][3], view[MZ_MAXPERMODEL][3];
	const float	*tips[MZ_MAXPERMODEL];
	vec3_t		fwd, right, up, target;
	int		i, n;

	if (!cl.viewent.model || !MZ_GunIsRetail ())
		return false;
	MZ_AngleVectors (r_refdef.viewangles, fwd, right, up);
	for (i = n = 0; i < MZ_NUMPOINTS && n < MZ_MAXPERMODEL; i++)
	{
		if (strcmp (mz_points[i].model, cl.viewent.model->name))
			continue;
		tips[n] = mz_points[i].tip;
		MZ_GunPoint (tips[n], world[n]);
		MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, world[n], view[n]);
		n++;
	}
	if (!n)
		return false;
	MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, org, target);
	*which = MZ_Nearest ((const float (*)[3]) view, n, target);
	*tip = tips[*which];
	VectorCopy (world[*which], muzzle);
	return true;
}

/* A HexenWorld session (connect hw://). */
static qboolean MZ_HW (void)
{
#if defined(H2W_INTEGRATED)
	return HWCL_Active ();
#else
	return false;
#endif
}

/* The server is in this process (single player, listen host), so the client's
 * entity numbers are its edict numbers.  Not while a demo plays, and not under
 * cl_muzzle_debug 2, the remote-server test mode.  Never in HexenWorld, whose
 * server is always another process, whatever sv still holds. */
static qboolean MZ_Local (void)
{
	return sv.active && !cls.demoplayback && cl_muzzle_debug.integer < 2 && !MZ_HW ();
}

/* The velocity an effect's missile flies at: the crossbow's per bolt, a
 * temp entity's its own. */
static const float *MZ_EffectVelocity (const mzslide_t *m)
{
	if (m->tent >= 0)
		return m->vel;
	if (m->efftype == CE_HW_XBOWSHOOT)
		return cl.Effects[m->effect].ef.Xbow.vel[m->bolt];
	return cl.Effects[m->effect].ef.Missile.velocity;
}

/* The server edict in slot num, where there is one: the exact owner and
 * velocity are read from it. */
static edict_t *MZ_ServerEdict (int num)
{
	edict_t	*ed;

	if (!MZ_Local () || num <= 0 || num >= sv.num_edicts)
		return NULL;
	ed = EDICT_NUM (num);
	return ed->free ? NULL : ed;
}

static qboolean MZ_OwnedByPlayer (int num)
{
	edict_t	*ed = MZ_ServerEdict (num);

	if (!ed || cl.viewentity <= 0 || cl.viewentity >= sv.num_edicts)
		return false;
	return ed->v.owner == (int) EDICT_TO_PROG (EDICT_NUM (cl.viewentity));
}

/* The sliding shot that slot num belongs to: on its movechain (the magic
 * missile's stars, the scarab's wings, the ice mace's corona) or owned by it
 * (the axe blade's tail, which the blade spawns a tick after itself).  Those
 * must slide with the shot, offset and clock both, or they part company. */
static mzslide_t *MZ_Parent (int num)
{
	edict_t	*ed = MZ_ServerEdict (num);
	int	i, k;

	if (!ed)
		return NULL;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];
		edict_t		*shot, *link;

		if (m->state != MZ_SLIDING || !(shot = MZ_ServerEdict (m->num)))
			continue;
		if (ed->v.owner == (int) EDICT_TO_PROG (shot))
			return m;
		for (link = shot, k = 0; k < MZ_MAX_CHAIN && link->v.movechain; k++)
		{
			link = PROG_TO_EDICT (link->v.movechain);
			if (link == ed)
				return m;
		}
	}
	return NULL;
}

/* Same as CL_Tracepos_f's trace, and for the same reason initialised by hand:
 * SV_RecursiveHullCheck never writes fraction on a miss. */
static qboolean MZ_WallBetween (vec3_t from, vec3_t to)
{
	trace_t	trace;

	if (!cl.worldmodel)
		return true;
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (to, trace.endpos);
	SV_RecursiveHullCheck (cl.worldmodel->hulls, 0, 0, 1, from, to, &trace);
	return trace.fraction < 1 || trace.allsolid || trace.startsolid;
}

/* m slides with parent: same offset and clock. */
static void MZ_Attach (mzslide_t *m, const mzslide_t *parent, const char *why)
{
	m->state = MZ_SLIDING;
	m->parent = (int)(parent - mz_slides);
	m->started = parent->started;
	m->start = parent->start;
	VectorCopy (m->ent->origin, m->seen);
	VectorCopy (parent->fwd, m->fwd);
	VectorCopy (parent->offset, m->offset);
	/* its slide length is held as its parent's, from the same firing eye */
	VectorCopy (parent->eyeshift, m->eyeshift);
	if (cl_muzzle_debug.integer)
		Con_Printf ("cl_muzzle: %s %d accept: %s ent %d\n", MZ_Name (m), MZ_Id (m), why, parent->num);
}

/* The proven sliding shot, already on screen, that a new shot first seen at
 * org, eye_dist from the eye, has just left (MZ_IsChild): measured to the path
 * from where that shot was last frame to where the server has it now. */
static mzslide_t *MZ_Inheritor (const mzslide_t *self, const vec3_t org, float eye_dist)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m == self || m->state != MZ_SLIDING || !m->started || m->effect >= 0 || m->tent >= 0 ||
		    m->pool >= 0 || m->hwent)
			continue;
		if (MZ_IsChild (MZ_SegmentDist (m->real, m->ent->msg_origins[0], org), eye_dist))
			return m;
	}
	return NULL;
}

/* Distance from org, or with to the path from org to to, to the centre of
 * the nearest entity already on screen that is not the player, not new this
 * frame and not one of our own slides: a shot nearer one of those than the
 * eye is that entity's.  -1 for none. */
static float MZ_OtherDistPath (const mzslide_t *self, const vec3_t org, const vec3_t to)
{
	float	best = -1;
	int	k, j;

	for (k = 1; k < cl.num_entities; k++)
	{
		entity_t	*e = &cl_entities[k];
		vec3_t		d;
		float		dist;

		if (k == self->num || k == cl.viewentity || !e->model ||
		    e->model->type == mod_brush || e->forcelink || MZ_Find (e))
			continue;
		for (j = 0; j < 3; j++)
			d[j] = e->origin[j] + 0.5f * (e->model->mins[j] + e->model->maxs[j]) - org[j];
		if (to)
		{
			vec3_t	centre;

			VectorAdd (org, d, centre);
			dist = MZ_SegmentDist (org, to, centre);
		}
		else
			dist = VectorLength (d);
		if (best < 0 || dist < best)
			best = dist;
	}
	return best;
}

static float MZ_OtherDist (const mzslide_t *self, const vec3_t org)
{
	return MZ_OtherDistPath (self, org, NULL);
}

/* The sliding first bolt of the volley m belongs to, if it was taken: of the
 * same effect, or the first part of the same temp-entity shot. */
static mzslide_t *MZ_VolleyLead (const mzslide_t *m)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*l = &mz_slides[i];

		if (l != m && l->state == MZ_SLIDING && !l->follower &&
		    ((l->effect >= 0 && l->effect == m->effect) ||
		     (l->tent >= 0 && m->tent >= 0 && l->group == m->group) ||
		     (l->pool >= 0 && m->pool >= 0 && l->group == m->group)))
			return l;
	}
	return NULL;
}

/* cl_muzzle_debug: the HexenWorld evidence behind a decision. */
static void MZ_PrintHW (const mzslide_t *m, const mz_candidate_t *c)
{
	Con_Printf ("cl_muzzle: hw %s %d type %d bolt %d: view model %s, rtt %.3f, "
		    "window %.3f, attack %.3fs ago, fresh %d, follower %d\n",
		    MZ_Name (m), MZ_Id (m), m->efftype, m->bolt,
		    cl.viewent.model ? cl.viewent.model->name : "none",
		    c->rtt, MZ_HW_Window (c->rtt), c->attack_age,
		    c->attack_fresh, c->follower);
}

/* Is m, first seen at org, the shot the gun in view just fired?  The cheap
 * rules run first; the muzzle, and off a local server the scan of every
 * other entity, only for a candidate that passed them. */
static void MZ_Judge_Shot (mzslide_t *m, const vec3_t org)
{
	mz_candidate_t	c;
	mz_verdict_t	v;
	vec3_t		fwd, right, up, d, muzzle = {0, 0, 0};
	int		which = -1;
	const float	*tip = NULL;
	mzslide_t	*parent = NULL;
	const float	*eye = r_refdef.vieworg, *angles = r_refdef.viewangles;
	vec3_t		aim, from;

	memset (&c, 0, sizeof(c));
	c.enabled = cl_muzzle.integer != 0;
	c.duration_ok = cl_muzzle_time.value > 0;
	c.entnum = m->num;
	c.viewentity = cl.viewentity;
	c.maxclients = cl.maxclients;
	c.chase = chase_active.integer != 0;
	c.intermission = cl.intermission != 0;
	c.dead = cl.v.health <= 0;
	/* R_ViewModelVisible's conditions, those the checks above leave */
	c.gun_hidden = !cl.viewent.model || !r_drawviewmodel.integer ||
		       !r_drawentities.integer || scr_viewsize.integer >= 140;
	c.has_point = true;		/* looked up below, if it gets that far */
	c.other_dist = -1;		/* likewise */
	c.local = MZ_Local () && m->num > 0;
	c.gone = c.local && !MZ_ServerEdict (m->num);
	c.owned = c.local && MZ_OwnedByPlayer (m->num);
	c.demo = cls.demoplayback;
	if (MZ_HW ())
	{
		c.hexenworld = true;
		c.hw_enabled = cl_muzzle_hw.integer != 0;
		c.efftype = m->efftype;
		c.gun_matches = cl.viewent.model &&
				MZ_HW_GunMatches (m->efftype, cl.viewent.model->name);
		c.attack_fresh = MZ_HW_AttackFresh (mz_attacktime, mz_hw_consumed, cl.time);
		c.follower = m->follower;
		c.lead_accepted = m->follower && MZ_VolleyLead (m) != NULL;
		c.rtt = mz_hw_rtt;
		/* the eye the server fired from, not the camera now */
		{
			const mz_hwsent_t	*s = MZ_HW_FiringEye (mz_hw_ring, mz_hw_lastack);

			if (s)
			{
				eye = s->eye;
				angles = s->angles;
			}
		}
	}
	VectorSubtract (r_refdef.vieworg, eye, m->eyeshift);
	VectorAdd (org, m->eyeshift, aim);	/* where it lies in the view now */
	MZ_AngleVectors (angles, fwd, right, up);
	if (c.owned)
		c.moving = !VectorCompare (MZ_ServerEdict (m->num)->v.velocity, vec3_origin);
	else if (m->effect >= 0 || m->tent >= 0)
	{	/* an effect brings its velocity: its motion is judged now */
		c.motion_known = true;
		c.moving = MZ_FliesOut (MZ_EffectVelocity (m), 1, fwd);
	}
	else if (MZ_FarFlyer (m))
	{	/* a pool carries missile models only (sv_ents.c,
		 * SV_AddMissileUpdate), never one at rest, and a packet entity
		 * of a kind a gun fires is a missile from its spawn; that ours
		 * flies out along the view is checked once it has moved
		 * (CL_Muzzle_HWPool, CL_Muzzle_HWEntities) */
		c.motion_known = true;
		c.moving = true;
	}
	VectorCopy (org, from);
	if (c.hexenworld)
	{
		MZ_ShotFromEye (org, eye, angles, &c.eye_dist, &c.front, d);
		if (MZ_FarFlyer (m))
		{	/* judged where it would have left, beside the eye */
			c.pooled = true;
			c.eye_dist = MZ_HW_OffAxis (c.eye_dist, c.front);
			VectorMA (org, -c.front, d, from);
		}
	}
	else
	{
		VectorSubtract (org, r_refdef.vieworg, d);
		c.eye_dist = VectorLength (d);
		c.front = DotProduct (d, fwd);
	}
	c.attack_age = (mz_attacktime < 0) ? -1 : cl.time - mz_attacktime;

	v = MZ_Judge (&c);
	if (v == MZ_ACCEPT)
	{
		c.has_point = MZ_Muzzle (aim, muzzle, &which, &tip);
		c.foreign_mesh = !c.has_point && MZ_GunIsForeign ();
		if (!c.local)
			c.other_dist = c.pooled ? MZ_OtherDistPath (m, from, org) : MZ_OtherDist (m, org);
		v = MZ_Judge (&c);
	}
	if (v == MZ_ACCEPT && m->effect < 0 && m->tent < 0 && m->pool < 0 && !m->hwent)
		parent = MZ_Inheritor (m, org, c.eye_dist);
	if (v == MZ_ACCEPT && !parent)
	{
		VectorSubtract (muzzle, org, m->offset);
		if (MZ_FarFlyer (m) ? MZ_HW_PoolOffsetTooLong (m->offset, m->eyeshift, fwd) :
		    MZ_OffsetTooLongShifted (m->offset, m->eyeshift))
			v = MZ_R_OFFSET;
		else if (MZ_WallBetween ((float *) org, muzzle))
			v = MZ_R_WALL;
	}

	if (v != MZ_ACCEPT)
	{
		if (cl_muzzle_debug.integer)
		{
			vec3_t	gap;

			/* for the log only: the cheap rules may have rejected it first */
			if (!tip)
				MZ_Muzzle (aim, muzzle, &which, &tip);
			VectorSubtract (muzzle, aim, gap);
			Con_Printf ("cl_muzzle: %s %d reject: %s (%s, eye %.1f, front %.1f, other %.1f, "
				    "muzzle %.1f, attack %.2fs ago)\n",
				    MZ_Name (m), MZ_Id (m), mz_verdict_names[v],
				    m->ent->model ? m->ent->model->name : "?",
				    c.eye_dist, c.front, c.other_dist,
				    tip ? VectorLength (gap) : -1.0, c.attack_age);
			if (c.hexenworld)
				MZ_PrintHW (m, &c);
		}
		MZ_Free (m);
		return;
	}
	if (parent)
	{
		MZ_Attach (m, parent, "inherits the slide of");
		return;
	}

	m->state = MZ_SLIDING;
	m->tip = tip;
	m->provisional = !c.local && !c.motion_known;
	m->seen_mtime = cl.mtime[0];
	VectorCopy (org, m->seen);
	VectorCopy (fwd, m->fwd);
	/* this attack has slid its shot; a volley's other bolts follow it */
	if (c.hexenworld && !c.follower)
		mz_hw_consumed = mz_attacktime;
	if (cl_muzzle_debug.integer && c.hexenworld)
		MZ_PrintHW (m, &c);
	if (cl_muzzle_debug.integer)
		Con_Printf ("cl_muzzle: %s %d accept: %s (%s), %s point %d "
			    "muzzle (%.3f %.3f %.3f) real (%.3f %.3f %.3f) offset %.3f\n",
			    MZ_Name (m), MZ_Id (m), c.local ? "owner" : m->provisional ?
			    (c.demo ? "provisional range+front" : "provisional range+front+attack") :
			    (c.demo ? "range+front+flying out" : "range+front+attack+flying out"),
			    m->ent->model ? m->ent->model->name : "?",
			    cl.viewent.model->name, which,
			    muzzle[0], muzzle[1], muzzle[2], org[0], org[1], org[2],
			    VectorLength (m->offset));
}

/*
 * A provisional shot is kept undrawn until the first server update after it
 * was seen -- one tick at most -- and is then drawn only if that update shows
 * it flying out along the view.  An entity the update left where it was
 * (held, so not resent) has not moved at all.  False: keep it undrawn.  A
 * shot that fails is dropped before it was ever drawn displaced; one that
 * passes is anchored to the gun on this, its first drawn frame.
 */
static qboolean MZ_Prove (mzslide_t *m)
{
	vec3_t	moved;
	double	dt = cl.mtime[0] - m->seen_mtime;

	if (dt <= 0)
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d undrawn, unproven\n", m->num);
		return false;
	}
	VectorSubtract (m->ent->msg_origins[0], m->seen, moved);
	if (!MZ_FliesOut (moved, dt, m->fwd))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d cancel: %s (moved %.1f, %.1f along the view, in %.3fs)"
				    ", drawn in its own place\n",
				    m->num, mz_verdict_names[MZ_R_NOTOUT], VectorLength (moved),
				    DotProduct (moved, m->fwd), dt);
		MZ_Free (m);
		return true;
	}
	if (cl_muzzle_debug.integer)
		Con_Printf ("cl_muzzle: ent %d confirmed: flew %.1f along the view in %.3fs\n",
			    m->num, DotProduct (moved, m->fwd), dt);
	m->provisional = false;
	return true;
}

/*
 * Draw m this frame: real + offset * weight.  trailstart, when given, is set
 * to where this frame's trail segment must start.  False: do not draw the
 * entity at all this frame (an unproven provisional shot).
 *
 * On its first drawn frame a shot's offset is taken afresh, from the gun as
 * last drawn to where the shot is now: messages since it was judged, or the
 * frames a provisional shot waited, may have moved either.  CL_Muzzle_ViewReady
 * then moves it onto the gun as this frame draws it.  The clock starts on that
 * frame, too: CL_LerpPoint can still move cl.time after the parse.
 */
static qboolean MZ_Slide (mzslide_t *m, float *trailstart)
{
	entity_t	*ent = m->ent;
	float		w;

	if (m->provisional && (!MZ_Prove (m) || m->state == MZ_FREE))
		return m->state != MZ_SLIDING;

	if (!m->started)
	{
		vec3_t	muzzle;

		if (m->tip)
		{
			if (!MZ_GunPoint (m->tip, muzzle))
			{
				MZ_Drop (m, "no view model");
				return true;
			}
			VectorSubtract (muzzle, ent->origin, m->offset);
		}
		else if (m->parent >= 0 && mz_slides[m->parent].started)
			VectorCopy (mz_slides[m->parent].offset, m->offset);
		if (MZ_FarFlyer (m) ? MZ_HW_PoolOffsetTooLong (m->offset, m->eyeshift, m->fwd) :
		    MZ_OffsetTooLongShifted (m->offset, m->eyeshift))
		{
			MZ_Drop (m, mz_verdict_names[MZ_R_OFFSET]);
			return true;
		}
		m->start = cl.time;
		m->started = true;
	}

	VectorCopy (ent->origin, m->real);
	w = MZ_Weight (cl.time - m->start, cl_muzzle_time.value);

	/* The trail runs on from where the shot was drawn last frame. */
	if (trailstart && m->drawn_valid)
		VectorCopy (m->drawn, trailstart);

	if (w > 0)
	{
		vec3_t	now;

		VectorMA (m->real, w, m->offset, now);
		/* never back along the way it is going */
		if (m->drawn_valid)
		{
			vec3_t	way;

			VectorSubtract (m->real, m->seen, way);
			if (VectorLength (way) > 1)
				VectorNormalize (way);
			else
				VectorCopy (m->fwd, way);
			MZ_HoldProgress (m->drawn, way, VectorLength (m->offset) * w, now);
		}
		else
		{	/* the first segment starts at the muzzle: no streak from the eye */
			if (trailstart)
				VectorCopy (now, trailstart);
			m->fresh = true;
			m->check = m->tip && cl_muzzle_debug.integer;
		}
		VectorCopy (now, m->drawn);
		m->drawn_valid = true;
		VectorCopy (now, ent->origin);
	}

	if (cl_muzzle_debug.integer)
	{
		Con_Printf ("cl_muzzle: %s %d real (%.3f %.3f %.3f) drawn (%.3f %.3f %.3f) w %.4f",
			    MZ_Name (m), MZ_Id (m), m->real[0], m->real[1], m->real[2],
			    ent->origin[0], ent->origin[1], ent->origin[2], w);
		if (trailstart)
			Con_Printf (" trail from (%.3f %.3f %.3f)", trailstart[0], trailstart[1], trailstart[2]);
		Con_Printf (w > 0 ? "\n" : " done\n");
	}

	/* Done: the real origin is drawn untouched from here on. */
	if (w <= 0)
		MZ_Free (m);
	return true;
}


void CL_Muzzle_Attack (void)
{
	mz_attacktime = cl.time;
}

void CL_Muzzle_NewEntity (int num)
{
	entity_t	*ent = &cl_entities[num];
	mzslide_t	*m, *parent;
	qboolean	same_life = ent->model == mz_life_model[num] &&
				    cl.time >= mz_life_time[num] &&
				    cl.time - mz_life_time[num] < MZ_SAME_LIFE;

	if ((m = MZ_Find (ent)) != NULL)
	{
		if (same_life && m->state == MZ_SLIDING)
		{	/* shed from a packet and resent: the same shot */
			if (cl_muzzle_debug.integer)
				Con_Printf ("cl_muzzle: ent %d resent, its slide goes on\n", num);
			return;
		}
		MZ_Free (m);	/* the slot holds a different entity now */
	}
	/* A rewind's replay is not drawn, and the camera it would be judged
	 * against is the one from before the rewind. */
	if (!cl_muzzle.integer || cls.demoseeking)
		return;
	if (same_life)
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d resent, judged already (%s)\n", num, ent->model->name);
		return;
	}
	mz_life_model[num] = ent->model;
	mz_life_time[num] = cl.time;

	if (!(m = MZ_Alloc (ent, num, -1)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d reject: %s\n", num, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	if (!MZ_OwnedByPlayer (num) && (parent = MZ_Parent (num)) != NULL)
	{
		MZ_Attach (m, parent, "attached to");
		return;
	}
	MZ_Judge_Shot (m, ent->msg_origins[0]);
}

void CL_Muzzle_NewEffect (int idx, entity_t *ent)
{
	mzslide_t	*m;
	int		i;

	/* the effect slot, or its entity, was something else a moment ago */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		m = &mz_slides[i];
		if (m->state != MZ_FREE && (m->ent == ent || m->effect == idx))
			MZ_Free (m);
	}
	if (!cl_muzzle.integer || cls.demoseeking)
		return;
	if (!(m = MZ_Alloc (ent, 0, idx)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: effect %d reject: %s\n", idx, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	m->efftype = cl.Effects[idx].type;
}

void CL_Muzzle_NewHWEffect (int idx)
{
	entity_t	*ents[MZ_MAXBOLTS];
	int		bolts[MZ_MAXBOLTS];
	int		type, mask, n, i, k;
	mzslide_t	*m;

	if (!cl_muzzle_hw.integer)
		return;
	type = cl.Effects[idx].type;
	if (type == CE_HW_XBOWSHOOT)
		mask = MZ_HW_VolleyMask (type, cl.Effects[idx].ef.Xbow.bolts,
					 cl.Effects[idx].ef.Xbow.turnedbolts,
					 cl.Effects[idx].ef.Xbow.activebolts);
	else
		mask = MZ_HW_VolleyMask (type, 1, 0, 1);
	for (i = n = 0; i < MZ_MAXBOLTS; i++)
	{
		if ((mask & (1 << i)) && (ents[n] = CL_EffectMissileEntity (idx, i)) != NULL)
			bolts[n++] = i;
	}
	/* the effect slot, or its entities, were something else a moment ago */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		m = &mz_slides[i];
		if (m->state == MZ_FREE)
			continue;
		for (k = 0; k < n && m->ent != ents[k]; k++)
			;
		if (m->effect == idx || k < n)
			MZ_Free (m);
	}
	if (!cl_muzzle.integer || cls.demoseeking)
		return;
	/* the first bolt is judged for the volley; the rest follow it */
	for (k = 0; k < n; k++)
	{
		if (!(m = MZ_Alloc (ents[k], 0, idx)))
		{
			if (cl_muzzle_debug.integer)
				Con_Printf ("cl_muzzle: effect %d reject: %s\n", idx, mz_verdict_names[MZ_R_FULL]);
			return;
		}
		m->efftype = type;
		m->bolt = bolts[k];
		m->follower = k > 0;
	}
}

void CL_Muzzle_HWEffectMoved (int idx, const entity_t *ent)
{
	int	i;

	if (!cl_muzzle_hw.integer || !mz_count)
		return;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m->state == MZ_FREE || m->effect != idx || m->ent != ent)
			continue;
		if (m->state == MZ_SLIDING)
			MZ_Drop (m, "the server moved it");
		else
			MZ_Free (m);
	}
}

void CL_Muzzle_NewHWTEnt (int type, int slot, unsigned int gen, entity_t *ent,
			  const vec3_t origin, const vec3_t velocity)
{
	mzslide_t	*m;
	qboolean	follower;
	int		efftype, i;

	if (!cl_muzzle_hw.integer)
		return;
	efftype = MZ_HW_TENT (type);
	/* the explosion slot, or its entity, was another flyer a moment ago */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		m = &mz_slides[i];
		if (m->state != MZ_FREE && (m->tent == slot || m->ent == ent))
			MZ_Free (m);
	}
	follower = MZ_HW_TEntJoins (efftype, realtime, origin,
				    mz_hw_tetype, mz_hw_tetime, mz_hw_teorg);
	if (!follower)
	{
		mz_hw_tegroup++;
		mz_hw_tetype = efftype;
		mz_hw_tetime = realtime;
		VectorCopy (origin, mz_hw_teorg);
	}
	if (!cl_muzzle.integer || cls.demoseeking || !MZ_HW_EffectGun (efftype))
		return;
	if (!(m = MZ_Alloc (ent, 0, -1)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: tent %d reject: %s\n", slot, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	m->tent = slot;
	m->tentgen = gen;
	m->group = mz_hw_tegroup;
	m->efftype = efftype;
	m->follower = follower;
	/* judged where the server put it, in CL_Muzzle_ApplyEffects */
	VectorCopy (origin, m->seen);
	VectorCopy (velocity, m->vel);
}

/* The slide made for explosion slot's allocation gen, if any. */
static mzslide_t *MZ_FindTEnt (int slot, unsigned int gen)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].tent == slot &&
		    mz_slides[i].tentgen == gen)
			return &mz_slides[i];
	}
	return NULL;
}

qboolean CL_Muzzle_HWTEntSlide (int slot, unsigned int gen, entity_t *ent,
				vec3_t origin, vec3_t oldorg, vec3_t real)
{
	mzslide_t	*m;

	if (!cl_muzzle_hw.integer || !mz_count || !(m = MZ_FindTEnt (slot, gen)) ||
	    m->state != MZ_SLIDING || m->ent != ent)
		return false;
	VectorCopy (origin, real);
	/* MZ_Slide works on the entity: hand it the real origin, take back the
	 * drawn one and where this frame's trail starts */
	VectorCopy (origin, ent->origin);
	if (!MZ_Slide (m, oldorg))
		return false;	/* an unproven shot: never one with a velocity */
	VectorCopy (ent->origin, origin);
	return true;
}

void CL_Muzzle_HWSent (int sequence)
{
	if (!cl_muzzle_hw.integer)
		return;
	MZ_HW_Record (mz_hw_ring, sequence, realtime, r_refdef.vieworg, r_refdef.viewangles);
}

void CL_Muzzle_HWAck (int ack)
{
	const mz_hwsent_t	*s;

	if (!cl_muzzle_hw.integer || ack == mz_hw_lastack)
		return;
	mz_hw_lastack = ack;
	if (!(s = MZ_HW_Sent (mz_hw_ring, ack)))
		return;		/* sent before the cvar went on, or long overwritten */
	mz_hw_rtt = MZ_HW_RttSample (mz_hw_rtt, realtime - s->time);
}

static void MZ_HW_Reset (void)
{
	mz_hw_consumed = -1;
	mz_hw_rtt = -1;
	mz_hw_lastack = -1;
	mz_hw_tetype = -1;
	mz_hw_tetime = -1;
	mz_hw_pmtype = -1;
	mz_hw_pmtime = -1;
	memset (mz_pool, 0, sizeof(mz_pool));
	mz_pool_n = 0;
	mz_pool_offset = 0;
	MZ_HW_RingClear (mz_hw_ring);
}

/* The explosion slot still holds the temp entity m was made for: not hit a
 * wall, not run out its time, not handed to another (HWCL_AllocExplosion
 * reuses the oldest when the pool is full). */
static qboolean MZ_TEntLive (const mzslide_t *m)
{
#if defined(H2W_INTEGRATED)
	return HWCL_TEntLive (m->tent, m->tentgen);
#else
	return false;
#endif
}

/* A slot can be dropped by CL_RelinkEntities, cleared by U_CLEAR_ENT or freed
 * by an effect ending without this module hearing of it: all of those leave
 * it without a model or with another effect type, and the entry goes.  A
 * temp entity's goes with its explosion: the server never moves one, each
 * 0.2 or 0.3 s of its flight comes as a new temp entity (axe.hc
 * axeblade_think, ...), and the one a slide was made for ends on its own.
 * A pooled flyer's goes with its track (MZ_HW_PoolUpdate). */
static qboolean MZ_Stale (const mzslide_t *m)
{
	if (m->tent >= 0)
		return !MZ_TEntLive (m);
	if (m->pool >= 0)
		return !mz_pool[m->pool].live || mz_pool[m->pool].id != m->poolid;
	if (m->effect >= 0)
		return cl.Effects[m->effect].type != m->efftype;
	return !m->ent->model;
}

/* The slide on pooled track k, as long as that track lives. */
static mzslide_t *MZ_FindPool (int k)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].pool == k &&
		    mz_slides[i].poolid == mz_pool[k].id)
			return &mz_slides[i];
	}
	return NULL;
}

/* The proven sliding pooled shot a new entry of its kind, first seen at org,
 * has just left (MZ_IsChild): the raven staff's shot splits in flight
 * (ravenstf.hc, split), and its new shots start at its real origin. */
static mzslide_t *MZ_PoolParent (const mzslide_t *self, const vec3_t org)
{
	vec3_t	d;
	int	i;

	if (!MZ_HW_PoolSplits (self->efftype))
		return NULL;
	VectorSubtract (org, r_refdef.vieworg, d);
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*l = &mz_slides[i];
		mz_track_t	*t;

		if (l == self || l->state != MZ_SLIDING || !l->started || l->pool < 0 ||
		    l->efftype != self->efftype)
			continue;
		t = &mz_pool[l->pool];
		if (MZ_IsChild (MZ_SegmentDist (t->prev, t->org, org), VectorLength (d)))
			return l;
	}
	return NULL;
}

/* New track k, entry p of the pool, of a kind a gun fires: a slide to be
 * judged, or one that carries on its parent's. */
static void MZ_NewPooled (int k, const mz_hwpooled_t *p)
{
	mz_track_t	*t = &mz_pool[k];
	entity_t	*ent = &mz_pool_ents[k];
	mzslide_t	*m, *parent;

	memset (ent, 0, sizeof(*ent));
	ent->model = p->model;
	VectorCopy (t->org, ent->origin);
	if (!(m = MZ_Alloc (ent, 0, -1)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: pool %d reject: %s\n", t->id, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	m->pool = k;
	m->poolid = t->id;
	m->efftype = t->kind;
	VectorCopy (t->org, m->seen);
	if ((parent = MZ_PoolParent (m, t->org)) != NULL)
	{
		m->follower = true;
		m->group = parent->group;
		m->flown = parent->flown;
		t->group = m->group;
		MZ_Attach (m, parent, "inherits the slide of");
		return;
	}
	m->follower = MZ_HW_PoolJoins (t->kind, realtime, t->org, mz_hw_pmtype, mz_hw_pmtime, mz_hw_pmorg);
	if (!m->follower)
	{
		mz_hw_tegroup++;
		mz_hw_pmtype = t->kind;
		mz_hw_pmtime = realtime;
		VectorCopy (t->org, mz_hw_pmorg);
	}
	m->group = mz_hw_tegroup;
}

void CL_Muzzle_HWPool (const mz_hwpooled_t *pooled, int count)
{
	float	orgs[MZ_HW_POOL_ENTRIES][3];
	int	kinds[MZ_HW_POOL_ENTRIES];
	int	i;

	if (!cl_muzzle_hw.integer)
		return;
	if (count > MZ_HW_POOL_ENTRIES)
		count = MZ_HW_POOL_ENTRIES;
	for (i = 0; i < count; i++)
	{
		VectorCopy (pooled[i].origin, orgs[i]);
		kinds[i] = MZ_HW_PoolKind (pooled[i].nails, pooled[i].type);
	}
	{
		const mz_hwsent_t	*s = MZ_HW_Sent (mz_hw_ring, mz_hw_lastack);

		MZ_HW_PoolUpdate (mz_pool, MZ_HW_POOL_TRACKS, &mz_pool_nextid,
				  (const float (*)[3]) orgs, kinds, count,
				  MZ_HW_PoolClock (s ? s->time : -1, realtime, &mz_pool_offset), mz_pool_of);
	}
	mz_pool_n = count;

	/* the slides on the tracks: gone with theirs, dropped when another
	 * shot's track crossed theirs, or when theirs, now its velocity is
	 * known, is not flying out along the view after all */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];
		mz_track_t	*t;

		if (m->state == MZ_FREE || m->pool < 0)
			continue;
		if (MZ_Stale (m))
		{
			if (cl_muzzle_debug.integer && m->state == MZ_SLIDING)
				Con_Printf ("cl_muzzle: pool %d gone mid-slide\n", m->poolid);
			MZ_Free (m);
			continue;
		}
		t = &mz_pool[m->pool];
		if (m->state != MZ_SLIDING)
			continue;
		if (t->ambiguous)
			MZ_Drop (m, "another shot's missile crossed it");
		else if (!m->flown && t->hasvel)
		{
			if (MZ_FliesOut (t->vel, 1, m->fwd))
				m->flown = true;
			else
				MZ_Drop (m, mz_verdict_names[MZ_R_NOTOUT]);
		}
	}

	if (!cl_muzzle.integer || cls.demoseeking)
		return;
	for (i = 0; i < count; i++)
	{
		int	k = mz_pool_of[i];

		if (k >= 0 && mz_pool[k].isnew && MZ_HW_EffectGun (kinds[i]))
			MZ_NewPooled (k, &pooled[i]);
	}
	/* all made just now, each volley's first in a lower slot than the rest,
	 * so in slot order each is judged before the rest follow it */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m->state != MZ_PENDING || m->pool < 0)
			continue;
		MZ_Judge_Shot (m, m->seen);
		if (m->state == MZ_SLIDING)
			mz_pool[m->pool].group = m->group;
	}
}

void CL_Muzzle_HWPoolSlide (int entry, entity_t *ent)
{
	mzslide_t	*m;
	int		k;

	if (!cl_muzzle_hw.integer || !mz_count || entry < 0 || entry >= mz_pool_n ||
	    (k = mz_pool_of[entry]) < 0)
		return;
	if (!(m = MZ_FindPool (k)) || m->state != MZ_SLIDING)
		return;
	/* drawn with a new entity each frame: the slide writes, and
	 * CL_Muzzle_ViewReady refits, the one drawn now */
	m->ent = ent;
	MZ_Slide (m, NULL);
}

/*
 * HexenWorld's packet entities (cl_muzzle_math.h, MZ_HW_EntKind).  An entity
 * keeps its number for its whole flight, so no tracker is needed: a slot
 * first seen, or seen with another model (HWCL_CopyEntity's reset), is a new
 * entity.  It is judged once the whole message is in (CL_Muzzle_HWEntities),
 * so a shot's wings find their ball whatever their numbers.  The slide writes
 * only the drawn origin, as in single player (CL_Muzzle_Apply), and
 * CL_Muzzle_BeginFrame puts the real one back before the relink lerps: the
 * state hwcl_server_state keeps, msg_origins and prediction never see it.
 * Removed, the entity has no model and its slide is stale (MZ_Stale).
 */
void CL_Muzzle_NewHWEntity (int num)
{
	entity_t	*ent;
	mzslide_t	*m;
	int		kind;

	if (!cl_muzzle_hw.integer || num <= 0 || num >= MAX_EDICTS)
		return;
	ent = &cl_entities[num];
	/* the slot held another entity until this message */
	if ((m = MZ_Find (ent)) != NULL)
	{
		if (m->state == MZ_SLIDING)
			MZ_Drop (m, "its slot holds another entity");
		else
			MZ_Free (m);
	}
	if (!cl_muzzle.integer || cls.demoseeking ||
	    !(kind = MZ_HW_EntKind (ent->model ? ent->model->name : NULL)))
		return;
	if (!(m = MZ_Alloc (ent, num, -1)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d reject: %s\n", num, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	m->hwent = true;
	m->efftype = kind;
	m->seen_mtime = cl.mtime[0];
	VectorCopy (ent->msg_origins[0], m->seen);
}

/* The sliding ball a new packet entity's wings belong to (MZ_HW_EntAttaches). */
static mzslide_t *MZ_EntParent (const mzslide_t *self)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*l = &mz_slides[i];

		if (l != self && l->state == MZ_SLIDING && l->hwent && l->parent < 0 &&
		    MZ_HW_EntAttaches (self->efftype, self->seen_mtime, self->seen,
				       l->efftype, l->seen_mtime, l->seen))
			return l;
	}
	return NULL;
}

/* Drop m and whatever rides its slide. */
static void MZ_DropWithChildren (mzslide_t *m, const char *why)
{
	int	i, idx = (int)(m - mz_slides);

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].parent == idx && &mz_slides[i] != m)
			MZ_Drop (&mz_slides[i], "its shot was dropped");
	}
	MZ_Drop (m, why);
}

void CL_Muzzle_HWEntities (void)
{
	int	i, pass;

	if (!cl_muzzle_hw.integer || !mz_count)
		return;
	/* the slides on packet entities: gone with their entities, and,
	 * once a ball's entity has moved, dropped unless it flew out along
	 * the view */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];
		vec3_t		moved;

		if (m->state == MZ_FREE || !m->hwent)
			continue;
		if (MZ_Stale (m))
		{
			MZ_Free (m);
			continue;
		}
		if (m->state != MZ_SLIDING || m->parent >= 0 || m->flown ||
		    VectorCompare (m->ent->msg_origins[0], m->seen))
			continue;
		VectorSubtract (m->ent->msg_origins[0], m->seen, moved);
		if (MZ_FliesOut (moved, cl.mtime[0] - m->seen_mtime, m->fwd))
			m->flown = true;
		else
			MZ_DropWithChildren (m, mz_verdict_names[MZ_R_NOTOUT]);
	}
	if (!cl_muzzle.integer || cls.demoseeking)
		return;
	/* the new ones: the shots judged, then the wings put on their balls */
	for (pass = 0; pass < 2; pass++)
	{
		for (i = 0; i < MZ_MAX_SLIDES; i++)
		{
			mzslide_t	*m = &mz_slides[i], *parent;

			if (m->state != MZ_PENDING || !m->hwent ||
			    (m->efftype == MZ_ENT_SCARABWINGS) != (pass == 1))
				continue;
			if (pass == 0)
				MZ_Judge_Shot (m, m->seen);
			else if ((parent = MZ_EntParent (m)) != NULL)
			{
				vec3_t	seen;

				/* MZ_Attach reads the entity's origin, which the
				 * relink has not yet moved to its first update */
				VectorCopy (m->seen, seen);
				MZ_Attach (m, parent, "attached to");
				VectorCopy (seen, m->seen);
			}
			else
				MZ_Free (m);
		}
	}
}

/* Every effect and packet entity still drawn where a slide put it goes back
 * to its real origin, before the slides are dropped wholesale; an effect
 * moves itself on from its origin, so one left drawn would carry the offset
 * for good, and the relink takes an entity's origin as last frame's. */
static void MZ_PutBackEffects (void)
{
	int	i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m->state != MZ_FREE && (m->effect >= 0 || m->hwent) && !MZ_Stale (m) &&
		    m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))
			VectorCopy (m->real, m->ent->origin);
	}
}

/* CL_UpdateEffects, about to draw ent's trail or particles from `from` to
 * `to` (its real origins): where to draw them while it slides.  0: as given;
 * 1: moved onto the drawn path; -1: skip them this frame (a shot not yet
 * judged, still drawn at the eye for this one frame). */
int CL_Muzzle_EffectTrail (const entity_t *ent, vec3_t from, vec3_t to)
{
	mzslide_t	*m;

	if (!cl_muzzle_hw.integer || !mz_count || !(m = MZ_Find (ent)) || m->effect < 0)
		return 0;
	if (m->state == MZ_PENDING)
		return -1;
	if (m->state != MZ_SLIDING || !m->started)
		return 0;
	MZ_TrailOnSlide (m->drawn_valid, m->drawn, m->offset,
			 MZ_Weight (cl.time - m->start, cl_muzzle_time.value), from, to);
	return 1;
}

void CL_Muzzle_BeginFrame (void)
{
	int	i, k;

	if (!mz_count)
		return;
#if defined(H2W_INTEGRATED)
	/* HexenWorld's entities are not this module's (#574); its client-effect
	 * shots are, under cl_muzzle_hw.  Turned off mid-slide, the drawn
	 * origins go back first, or the effects fly on from them. */
	if (HWCL_Active () && !cl_muzzle_hw.integer)
	{
		MZ_PutBackEffects ();
		CL_Muzzle_Clear ();
		return;
	}
#endif

	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m->state == MZ_FREE)
			continue;
		if (MZ_Stale (m))
		{
			if (cl_muzzle_debug.integer && m->state == MZ_SLIDING)
				Con_Printf ("cl_muzzle: %s %d gone mid-slide\n", MZ_Name (m), MZ_Id (m));
			MZ_Free (m);
			continue;
		}
		m->fresh = false;
		/* cl_muzzle_debug: the gun has now been drawn on the frame the
		 * shot was first drawn.  Report how far apart the two were. */
		if (m->check)
		{
			vec3_t	tip, apart;

			if (MZ_GunPoint (m->tip, tip))
			{
				VectorSubtract (m->drawn, tip, apart);
				Con_Printf ("cl_muzzle: %s %d first frame on screen: gun tip (%.3f %.3f %.3f) "
					    "shot (%.3f %.3f %.3f) apart %.3f\n", MZ_Name (m), MZ_Id (m),
					    tip[0], tip[1], tip[2], m->drawn[0], m->drawn[1], m->drawn[2],
					    VectorLength (apart));
			}
			m->check = false;
		}
		/* Put the real origin back before anything lerps from it.  Only
		 * over our own write: when CL_ParseUpdate has since set a fresh
		 * real origin (a forcelink), that one stands. */
		if (m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))
			VectorCopy (m->real, m->ent->origin);
		if (!cl_muzzle.integer)
			MZ_Free (m);
	}

	/* A shot's attachments parsed ahead of it in the same message: their
	 * own parse could not find it yet.  forcelink marks an entity new this
	 * frame, until the relink below clears it. */
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state == MZ_SLIDING && !mz_slides[i].started &&
		    MZ_ServerEdict (mz_slides[i].num))
			break;
	}
	if (i == MZ_MAX_SLIDES)
		return;
	for (k = 1; k < cl.num_entities; k++)
	{
		entity_t	*ent = &cl_entities[k];
		mzslide_t	*parent, *m;

		if (!ent->model || !ent->forcelink || MZ_Find (ent) || MZ_OwnedByPlayer (k))
			continue;
		if ((parent = MZ_Parent (k)) != NULL && (m = MZ_Alloc (ent, k, -1)) != NULL)
		{
			mz_life_model[k] = ent->model;
			mz_life_time[k] = cl.time;
			MZ_Attach (m, parent, "attached to");
		}
	}
}

/* V_RenderView, once this frame's gun is placed: a shot first drawn this frame
 * is put exactly on the tip of the gun as it will be drawn (the relink placed
 * it from last frame's gun; a step, a turn, a damage kick or the bob moved the
 * gun since), and its attachments take its offset.  With no gun this frame the
 * slides are dropped.  Lights and the zero-length first trail segment keep the
 * relink's position for this one frame. */
void CL_Muzzle_ViewReady (void)
{
	int	i, pass;

	if (!mz_count)
		return;
	for (pass = 0; pass < 2; pass++)
	{
		for (i = 0; i < MZ_MAX_SLIDES; i++)
		{
			mzslide_t	*m = &mz_slides[i];
			vec3_t		tip, offset, moved;

			if (m->state != MZ_SLIDING || !m->fresh || (pass == 0) != (m->tip != NULL))
				continue;
			if (pass == 0)
			{
				if (!MZ_GunPoint (m->tip, tip))
				{
					MZ_Drop (m, "no view model");
					continue;
				}
				VectorSubtract (tip, m->real, offset);
			}
			else if (m->parent >= 0 && mz_slides[m->parent].state == MZ_SLIDING)
				VectorCopy (mz_slides[m->parent].offset, offset);
			else
			{
				MZ_Drop (m, "its shot was dropped");
				continue;
			}
			if (MZ_FarFlyer (m) ? MZ_HW_PoolOffsetTooLong (offset, m->eyeshift, m->fwd) :
			    MZ_OffsetTooLongShifted (offset, m->eyeshift))
			{
				MZ_Drop (m, mz_verdict_names[MZ_R_OFFSET]);
				continue;
			}
			/* the first frame's weight is 1 */
			VectorCopy (offset, m->offset);
			VectorAdd (m->real, offset, tip);
			VectorSubtract (tip, m->drawn, moved);
			VectorCopy (tip, m->drawn);
			VectorCopy (tip, m->ent->origin);
			if (cl_muzzle_debug.integer)
				Con_Printf ("cl_muzzle: %s %d refit to the gun as drawn, moved %.3f, drawn (%.3f %.3f %.3f)\n",
					    MZ_Name (m), MZ_Id (m), VectorLength (moved),
					    m->drawn[0], m->drawn[1], m->drawn[2]);
		}
	}
}

qboolean CL_Muzzle_InGunSpace (const entity_t *ent)
{
	const entity_t		*gun = &cl.viewent;
	const mzslide_t		*m;
	float			shot_radius, gun_radius, fovscale;

	/* R_ViewModelVisible's conditions: no gun drawn, no slice to share */
	if (!mz_count || !ent->model || !gun->model || !r_drawviewmodel.integer ||
	    !r_drawentities.integer || scr_viewsize.integer >= 140 ||
	    chase_active.integer || cl.v.health <= 0)
		return false;
	/* drawn displaced this frame, not yet put back on its real path */
	if (!(m = MZ_Find (ent)) || m->state != MZ_SLIDING || !m->drawn_valid ||
	    !VectorCompare (ent->origin, m->drawn))
		return false;
	shot_radius = MZ_BoundsRadius (ent->model->mins, ent->model->maxs);
	if (ent->scale > 100)
		shot_radius *= ent->scale / 100.0f;
	/* the gun is widened by its FOV correction, never narrowed */
	fovscale = V_GunFovScale ();
	if (fovscale < 1)
		fovscale = 1;
	gun_radius = MZ_BoundsRadius (gun->model->mins, gun->model->maxs) * fovscale;
	if (gun->model->type == mod_alias)
	{	/* and moved by cl_gun_x/y/z */
		vec3_t	offset;

		V_GunOffset (MZ_GunHeader (gun->model)->scale, fovscale, offset);
		gun_radius += VectorLength (offset);
	}
	return MZ_InGunReach (ent->origin, shot_radius, r_refdef.vieworg, gun->origin, gun_radius);
}

qboolean CL_Muzzle_Apply (entity_t *ent, vec3_t trailstart)
{
	mzslide_t	*m;

	if (!mz_count || !(m = MZ_Find (ent)) || m->state != MZ_SLIDING)
		return true;
	return MZ_Slide (m, trailstart);
}

void CL_Muzzle_ApplyEffects (void)
{
	int	i, pass;

	if (!mz_count)
		return;
	/* Pass 0 judges each volley's first bolt and each shot's first part,
	 * pass 1 the rest, which follow it (MZ_VolleyLead) wherever the pool
	 * put them, pass 2 slides the effects.  An effect is judged where it
	 * is first drawn, a temp entity where the server put it; an effect
	 * brings its velocity, so it is never provisional.  A temp entity
	 * slides as HWCL_UpdateTempEntities moves it. */
	for (pass = 0; pass < 3; pass++)
	{
		for (i = 0; i < MZ_MAX_SLIDES; i++)
		{
			mzslide_t	*m = &mz_slides[i];

			if (m->state == MZ_FREE || (m->effect < 0 && m->tent < 0))
				continue;
			if (pass == 0 && MZ_Stale (m))
				MZ_Free (m);
			else if (pass < 2 && m->state == MZ_PENDING && m->follower == (pass == 1))
				MZ_Judge_Shot (m, m->tent >= 0 ? m->seen : m->ent->origin);
			else if (pass == 2 && m->state == MZ_SLIDING && m->tent < 0)
				MZ_Slide (m, NULL);
		}
	}
}

void CL_Muzzle_Removed (int num)
{
	if (num > 0 && num < MAX_EDICTS)
		mz_removed[num] = true;
}

qboolean CL_Muzzle_TakeRemoved (int num)
{
	qboolean	r;

	if (num <= 0 || num >= MAX_EDICTS)
		return false;
	r = mz_removed[num];
	mz_removed[num] = false;
	return r;
}

void CL_Muzzle_Clear (void)
{
	memset (mz_slides, 0, sizeof(mz_slides));
	memset (mz_life_model, 0, sizeof(mz_life_model));
	memset (mz_life_time, 0, sizeof(mz_life_time));
	memset (mz_removed, 0, sizeof(mz_removed));
	mz_count = 0;
	mz_attacktime = -1;
	MZ_HW_Reset ();
}

void CL_Muzzle_SaveState (demostate_t *s)
{
	DemoState_Put (s, mz_slides, sizeof(mz_slides));
	DemoState_Put (s, &mz_count, sizeof(mz_count));
}

/* The slides come back with the entities whose origins they wrote, so the
 * next frame puts the right real origins back.  An effect still waiting to be
 * judged would be judged against the camera from before the rewind: drop it. */
void CL_Muzzle_RestoreState (const byte **cur)
{
	int	i;

	DemoState_Get (cur, mz_slides, sizeof(mz_slides));
	DemoState_Get (cur, &mz_count, sizeof(mz_count));
	memset (mz_removed, 0, sizeof(mz_removed));
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		if (mz_slides[i].state == MZ_PENDING)
			MZ_Free (&mz_slides[i]);
	}
}

void CL_Muzzle_Init (void)
{
	Cvar_RegisterVariable (&cl_muzzle);
	Cvar_RegisterVariable (&cl_muzzle_time);
	Cvar_RegisterVariable (&cl_muzzle_debug);
	Cvar_RegisterVariable (&cl_muzzle_hw);
	MZ_HW_Reset ();
}
