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

#if !defined(GLQUAKE)
/* r_main.c's; glquake.h declares the GL renderer's */
extern cvar_t	r_drawviewmodel, r_drawentities;
#endif

/* 0 draws your shots from the eye, as vanilla does; 1 from the weapon. */
cvar_t	cl_muzzle = {"cl_muzzle", "1", CVAR_ARCHIVE};
/* Seconds the drawn shot takes to slide from the muzzle onto its real path. */
cvar_t	cl_muzzle_time = {"cl_muzzle_time", "0.1", CVAR_ARCHIVE};
/* 1 prints every accept and reject decision, and the real and drawn origin of
 * every sliding shot on every frame.  The in-engine tests read these lines. */
cvar_t	cl_muzzle_debug = {"cl_muzzle_debug", "0", CVAR_NONE};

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
 * slide: the melee weapons, the sunstaff's beam.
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
	qboolean	started;	/* start set and the camera's move added */
	qboolean	drawn_valid;	/* drawn holds last frame's drawn origin */
	double		start;
	vec3_t		offset;
	vec3_t		real;		/* the real origin, put back before the lerp */
	vec3_t		drawn;		/* what was written over it */
} mzslide_t;

static mzslide_t	mz_slides[MZ_MAX_SLIDES];
static int		mz_count;
static double		mz_attacktime = -1;
/* The view entity's origin when the last frame was drawn: the camera and the
 * gun the muzzle was taken from were placed from it. */
static vec3_t		mz_viewold;


static void MZ_Free (mzslide_t *m)
{
	memset (m, 0, sizeof(*m));
	mz_count--;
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
			mz_count++;
			return m;
		}
	}
	return NULL;
}

static const char *MZ_Name (const mzslide_t *m)
{
	return (m->effect >= 0) ? "effect" : "ent";
}

static int MZ_Id (const mzslide_t *m)
{
	return (m->effect >= 0) ? m->effect : m->num;
}

/* Where the view model drew tip on the last frame, in world space and in the
 * world's projection. */
static void MZ_GunPoint (const float *tip, vec3_t out)
{
	entity_t	*gun = &cl.viewent;
	vec3_t		local, fwd, right, up;
#if defined(GLQUAKE)
	float		fovscale = 1.0f;
#endif

	VectorCopy (tip, local);
#if defined(GLQUAKE)
	/* R_AliasModelTransform's viewmodel treatment, in the same order: the
	 * model's side and up axes scale with cl_gun_fovscale above fov 90, and
	 * cl_gun_x/y/z are added after it, in its units. */
	if (scr_fov.value > 90.f && cl_gun_fovscale.value)
	{
		fovscale = tan(scr_fov.value * (0.5f * M_PI / 180.f));
		fovscale = 1.f + (fovscale - 1.f) * cl_gun_fovscale.value;
	}
	local[1] *= fovscale;
	local[2] *= fovscale;
	if (gun->model->type == mod_alias)
	{
		aliashdr_t	*hdr = (aliashdr_t *) Mod_Extradata (gun->model);

		local[0] += cl_gun_z.value * hdr->scale[2];
		local[1] += cl_gun_x.value * hdr->scale[0] * fovscale;
		local[2] += cl_gun_y.value * hdr->scale[1] * fovscale;
	}
#endif
	MZ_EntityAxes (gun->angles, fwd, right, up);
	MZ_LocalToWorld (gun->origin, fwd, right, up, local, out);

#if defined(GLQUAKE)
	if (r_viewmodel_fov.value > 0 && r_refdef.vrect.height > 0)
	{
		vec3_t	eye;

		MZ_AngleVectors (r_refdef.viewangles, fwd, right, up);
		MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, out, eye);
		MZ_ViewmodelFovToWorld (eye, r_refdef.fov_x, r_refdef.fov_y,
					r_viewmodel_fov.value,
					(float)r_refdef.vrect.width / (float)r_refdef.vrect.height);
		MZ_LocalToWorld (r_refdef.vieworg, fwd, right, up, eye, out);
	}
#endif
}

/* The muzzle of the gun in view nearest org, or false for a gun with none. */
static qboolean MZ_Muzzle (const vec3_t org, vec3_t muzzle, int *which)
{
	float		world[MZ_MAXPERMODEL][3], view[MZ_MAXPERMODEL][3];
	vec3_t		fwd, right, up, target;
	int		i, n;

	if (!cl.viewent.model)
		return false;
	MZ_AngleVectors (r_refdef.viewangles, fwd, right, up);
	for (i = n = 0; i < MZ_NUMPOINTS && n < MZ_MAXPERMODEL; i++)
	{
		if (strcmp (mz_points[i].model, cl.viewent.model->name))
			continue;
		MZ_GunPoint (mz_points[i].tip, world[n]);
		MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, world[n], view[n]);
		n++;
	}
	if (!n)
		return false;
	MZ_WorldToLocal (r_refdef.vieworg, fwd, right, up, org, target);
	*which = MZ_Nearest ((const float (*)[3]) view, n, target);
	VectorCopy (world[*which], muzzle);
	return true;
}

/* The server is in this process (single player, listen host), so the client's
 * entity numbers are its edict numbers.  Not while a demo plays. */
static qboolean MZ_Local (void)
{
	return sv.active && !cls.demoplayback;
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

static void MZ_Attach (mzslide_t *m, const mzslide_t *parent)
{
	m->state = MZ_SLIDING;
	m->started = parent->started;
	m->start = parent->start;
	VectorCopy (parent->offset, m->offset);
	if (cl_muzzle_debug.integer)
		Con_Printf ("cl_muzzle: ent %d accept: attached to ent %d\n",
			    m->num, parent->num);
}

/* Is m, first seen at org, the shot the gun in view just fired?  If so it
 * starts sliding, from the muzzle point nearest it. */
static void MZ_Judge_Shot (mzslide_t *m, const vec3_t org)
{
	mz_candidate_t	c;
	mz_verdict_t	v;
	vec3_t		fwd, right, up, d, muzzle;
	int		which = -1;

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
	c.has_point = MZ_Muzzle (org, muzzle, &which);
	c.local = MZ_Local () && m->num > 0;
	c.gone = c.local && !MZ_ServerEdict (m->num);
	c.owned = c.local && MZ_OwnedByPlayer (m->num);
	c.moving = c.owned && !VectorCompare (MZ_ServerEdict (m->num)->v.velocity, vec3_origin);
	c.demo = cls.demoplayback;
	MZ_AngleVectors (r_refdef.viewangles, fwd, right, up);
	VectorSubtract (org, r_refdef.vieworg, d);
	c.eye_dist = VectorLength (d);
	c.front = DotProduct (d, fwd);
	c.attack_age = (mz_attacktime < 0) ? -1 : cl.time - mz_attacktime;

	v = MZ_Judge (&c);
	if (v == MZ_ACCEPT)
	{
		VectorSubtract (muzzle, org, m->offset);
		if (MZ_OffsetTooLong (m->offset))
			v = MZ_R_OFFSET;
		else if (MZ_WallBetween ((float *) org, muzzle))
			v = MZ_R_WALL;
	}

	if (cl_muzzle_debug.integer)
	{
		if (v == MZ_ACCEPT)
			Con_Printf ("cl_muzzle: %s %d accept: %s (%s), %s point %d "
				    "muzzle (%.3f %.3f %.3f) real (%.3f %.3f %.3f) offset %.3f\n",
				    MZ_Name (m), MZ_Id (m), c.local ? "owner" :
				    (c.demo ? "range+front" : "range+front+attack"),
				    m->ent->model ? m->ent->model->name : "?",
				    cl.viewent.model->name, which,
				    muzzle[0], muzzle[1], muzzle[2], org[0], org[1], org[2],
				    VectorLength (m->offset));
		else
			Con_Printf ("cl_muzzle: %s %d reject: %s (%s, eye %.1f, front %.1f)\n",
				    MZ_Name (m), MZ_Id (m), mz_verdict_names[v],
				    m->ent->model ? m->ent->model->name : "?",
				    c.eye_dist, c.front);
	}

	if (v == MZ_ACCEPT)
		m->state = MZ_SLIDING;
	else
		MZ_Free (m);
}

/* Draw m this frame: real + offset * weight.  trailstart, when given, is set
 * to where this frame's trail segment must start. */
static void MZ_Slide (mzslide_t *m, float *trailstart)
{
	entity_t	*ent = m->ent;
	float		w;

	if (!m->started)
	{	/* The muzzle came from last frame's gun.  This frame's gun
		 * is placed from the view entity's new origin, so move the
		 * muzzle with it, and start the clock on the frame the shot
		 * is first drawn: CL_LerpPoint can still move cl.time after
		 * the parse that found the shot. */
		vec3_t	moved = {0, 0, 0};

		if (cl.viewentity > 0 && cl.viewentity < MAX_EDICTS)
		{
			VectorSubtract (cl_entities[cl.viewentity].origin, mz_viewold, moved);
			VectorAdd (m->offset, moved, m->offset);
		}
		/* a teleport on the frame of the shot */
		if (MZ_OffsetTooLong (m->offset))
		{
			if (cl_muzzle_debug.integer)
				Con_Printf ("cl_muzzle: %s %d reject: %s, after the view moved\n",
					    MZ_Name (m), MZ_Id (m), mz_verdict_names[MZ_R_OFFSET]);
			MZ_Free (m);
			return;
		}
		m->start = cl.time;
		m->started = true;
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: %s %d first drawn, view moved %.3f, muzzle (%.3f %.3f %.3f)\n",
				    MZ_Name (m), MZ_Id (m), VectorLength (moved),
				    ent->origin[0] + m->offset[0], ent->origin[1] + m->offset[1],
				    ent->origin[2] + m->offset[2]);
	}

	VectorCopy (ent->origin, m->real);
	w = MZ_Weight (cl.time - m->start, cl_muzzle_time.value);

	/* The trail runs on from where the shot was drawn last frame. */
	if (trailstart && m->drawn_valid)
		VectorCopy (m->drawn, trailstart);

	if (w > 0)
	{
		VectorMA (m->real, w, m->offset, m->drawn);
		/* The first segment starts at the muzzle: no streak from the eye. */
		if (trailstart && !m->drawn_valid)
			VectorCopy (m->drawn, trailstart);
		m->drawn_valid = true;
		VectorCopy (m->drawn, ent->origin);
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
}


void CL_Muzzle_Attack (void)
{
	mz_attacktime = cl.time;
}

void CL_Muzzle_NewEntity (int num)
{
	entity_t	*ent = &cl_entities[num];
	mzslide_t	*m, *parent;

	if ((m = MZ_Find (ent)) != NULL)
		MZ_Free (m);	/* the slot holds a different entity now */
	/* A rewind's replay is not drawn, and the camera it would be judged
	 * against is the one from before the rewind. */
	if (!cl_muzzle.integer || cls.demoseeking)
		return;

	if (!(m = MZ_Alloc (ent, num, -1)))
	{
		if (cl_muzzle_debug.integer)
			Con_Printf ("cl_muzzle: ent %d reject: %s\n", num, mz_verdict_names[MZ_R_FULL]);
		return;
	}
	if (!MZ_OwnedByPlayer (num) && (parent = MZ_Parent (num)) != NULL)
	{
		MZ_Attach (m, parent);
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

/* A slot can be dropped by CL_RelinkEntities, cleared by U_CLEAR_ENT or freed
 * by an effect ending without this module hearing of it: all of those leave
 * it without a model or with another effect type, and the entry goes. */
static qboolean MZ_Stale (const mzslide_t *m)
{
	if (m->effect >= 0)
		return cl.Effects[m->effect].type != m->efftype;
	return !m->ent->model;
}

void CL_Muzzle_BeginFrame (void)
{
	int	i, k;

	if (!mz_count)
		return;
	if (cl.viewentity > 0 && cl.viewentity < MAX_EDICTS)
		VectorCopy (cl_entities[cl.viewentity].origin, mz_viewold);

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
			MZ_Attach (m, parent);
	}
}

void CL_Muzzle_Apply (entity_t *ent, vec3_t trailstart)
{
	mzslide_t	*m;

	if (!mz_count || !(m = MZ_Find (ent)) || m->state != MZ_SLIDING)
		return;
	MZ_Slide (m, trailstart);
}

void CL_Muzzle_ApplyEffects (void)
{
	int	i;

	if (!mz_count)
		return;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
	{
		mzslide_t	*m = &mz_slides[i];

		if (m->state == MZ_FREE || m->effect < 0)
			continue;
		if (MZ_Stale (m))
			MZ_Free (m);
		else if (m->state == MZ_PENDING)
			MZ_Judge_Shot (m, m->ent->origin);	/* where it is first drawn */
		if (m->state == MZ_SLIDING)
			MZ_Slide (m, NULL);
	}
}

void CL_Muzzle_Clear (void)
{
	memset (mz_slides, 0, sizeof(mz_slides));
	mz_count = 0;
	mz_attacktime = -1;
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
}
