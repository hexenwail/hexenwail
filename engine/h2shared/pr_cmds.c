/* pr_cmds.c -- prog commands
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

#include "quakedef.h"
#include "pr_server.h"
#include "quake_sound.h"
#include "quake_tent.h"
#ifdef PR_EXEC_LIVE
#include "pr_exec_live.h"
#include "pr_animation.h"
#include "pr_image.h"

/* rust/src/pr_builtins.rs. Host actions, including any operation that can
 * abort or reenter QC, take place only between calls to these leaves. */
float VM_Roll (int, int, float);
float VM_Round (float, int);
float VM_Fabs (float);
float VM_Floor (float);
float VM_Ceil (float);
float VM_VLength (const float *, int);
void VM_Normalize (const float *, float *);
float VM_Yaw (const float *);
void VM_Angles (const float *, float *);
float VM_Turn (float *, float, float);
int VM_SetBounds (const float *, const float *, float *, float *, float *);
int VM_CacheSlot (const char *const *, int, const char *);
int VM_Cached (const char *const *, int, const char *);
int VM_UseQuakeSound (const char *const *, int, const char *, const char *, int);
int VM_CanPrecache (int, int, int, int);
int VM_PrecacheSlot (const char *const *, int, const char *, int, int, int);
int VM_SoundVolume (float);
int VM_SoundAttenuation (float);
int VM_ValidChannel (int);
const char *VM_CvarName (const char *, int);
int VM_ClientIndex (int, int);
float VM_Protocol (int, int, int);
int VM_SuppressPrint (int, int, int);
int VM_PrintRecipient (int, int, int, int);
size_t VM_AppendString (char *, size_t, size_t, const char *);
int VM_PrintToken (const char **, int *);
void VM_FormatFloat (char *, float);
void VM_FormatVector (char *, const float *);
float VM_StyleValue (const int *, int, float, int);
int VM_StaticStyle (float, int, float, int *);

struct vm_builtin_fields {
	size_t free, vars, origin, mins, maxs, solid, chain, damage, team;
};
static const struct vm_builtin_fields builtin_fields = {
	offsetof(edict_t, free), offsetof(edict_t, v), offsetof(edict_t, v.origin),
	offsetof(edict_t, v.mins), offsetof(edict_t, v.maxs), offsetof(edict_t, v.solid),
	offsetof(edict_t, v.chain), offsetof(edict_t, v.takedamage), offsetof(edict_t, v.team)
};
struct vm_builtin_edicts {
	const struct vm_builtin_fields *fields;
	edict_t *base;
	int stride, count;
};
static struct vm_builtin_edicts PR_BuiltinEdicts (void)
{
	struct vm_builtin_edicts edicts = { &builtin_fields, sv.edicts, pr_edict_size, sv.num_edicts };
	return edicts;
}
int VM_FindRadius (const struct vm_builtin_edicts *, const float *, float, int);
int VM_FindEntity (const struct vm_builtin_edicts *, int, int, const char *, int *);
void VM_DropEnd (const float *, float *);
int VM_Land (float, int, const float *, float *);
struct vm_aim {
	vec3_t start, end, straight;
	edict_t *shooter;
	const float *shot;
	float damage, best_score, score;
	int center, candidate, best;
};
void VM_StartAim (struct vm_aim *, const struct vm_builtin_fields *, edict_t *,
		const float *, const float *, int, int, int);
int VM_ResumeAim (struct vm_aim *, const struct vm_builtin_edicts *, edict_t *,
		int, float, const float *, float *);
#endif
#ifndef H2W
#include "localization.h"
#include "q_ctype.h"
#endif
#ifdef PLATFORM_WINDOWS
#include <windows.h>
#endif
#ifdef PLATFORM_UNIX
#include <signal.h>
#include <unistd.h>
#endif

#if !defined(H2W)
#define SV_NETMSG(_c)	(_c)->message
#define SV_CHECKCLTIME	0.1
#else
#define SV_NETMSG(_c)	(_c)->netchan.message
#define SV_CHECKCLTIME	HX_FRAME_TIME
#endif

static int PR_MaxSounds (void)
{
#ifdef H2W
	return MAX_SOUNDS;
#else
	return SV_MaxSounds ();
#endif
}

static qboolean PR_ByteAmbientSound (void)
{
#ifdef H2W
	return true;
#else
	return sv_protocol == PROTOCOL_RAVEN_111;
#endif
}

#define	STRINGTEMP_BUFFERS		16
#define	STRINGTEMP_LENGTH		1024
static	char	pr_string_temp[STRINGTEMP_BUFFERS][STRINGTEMP_LENGTH];
static	byte	pr_string_tempindex = 0;

static char *PR_GetTempString (void)
{
	return pr_string_temp[(STRINGTEMP_BUFFERS-1) & ++pr_string_tempindex];
}

#define	RETURN_EDICT(e) (((int *)pr_globals)[OFS_RETURN] = EDICT_TO_PROG(e))
#define	RETURN_STRING(s) (((int *)pr_globals)[OFS_RETURN] = PR_SetEngineString(s))

#define	MSG_BROADCAST	0		// unreliable to all
#define	MSG_ONE		1		// reliable to one (msg_entity)
#define	MSG_ALL		2		// reliable to all
#define	MSG_INIT	3		// write to the init string
#if defined(H2W)
#define	MSG_MULTICAST	4		// for multicast()
#endif


#if defined(SERVERONLY)
static int	d_lightstylevalue[MAX_LIGHTSTYLES];	// raw QC levels from PF_lightstylestatic
#else
extern int	d_lightstylevalue[256];
#endif
static sizebuf_t *WriteDest (void);

#ifndef H2W
/* Sink for QC broadcast writes after the datagram has been abandoned for this
 * frame.  allowoverflow so it can never itself be the thing that dies; it is
 * SZ_Clear'd whenever it is handed out, so a single record cannot outgrow it
 * either. */
#define QC_DATAGRAM_RESERVE	1024
static byte		qc_datagram_bin_buf[NET_MAXMESSAGE];
static sizebuf_t	qc_datagram_bin = {
	true,			/* allowoverflow */
	false,			/* overflowed */
	qc_datagram_bin_buf,
	NET_MAXMESSAGE,		/* maxsize */
	0,			/* cursize */
	"qc_datagram_bin"
};

/*
=================
SV_BroadcastDest

The guarded destination for everything QC can put in sv.datagram.  Returns the
real datagram while there is room, and a bin once there is not.

Callers with a KNOWN record size should take this ONCE and write every field to
what it returns: the reserve below is far larger than any single engine record,
so once this hands back the real datagram the whole record is guaranteed to
fit.  Re-calling it per field could hand back the bin midway and truncate.
=================
*/
static sizebuf_t *SV_BroadcastDest (void)
{
	if (sv_datagram_dropped)
		return &qc_datagram_bin;

	if (sv.datagram.cursize + QC_DATAGRAM_RESERVE > sv.datagram.maxsize)
	{
		Con_Printf ("%s: broadcast datagram full (%d of %d), dropping this "
			    "frame's broadcast data\n", __thisfunc__,
			    sv.datagram.cursize, sv.datagram.maxsize);
		SZ_Clear (&sv.datagram);
		sv_datagram_dropped = true;
		SZ_Clear (&qc_datagram_bin);
		return &qc_datagram_bin;
	}

	return &sv.datagram;
}
#else
static sizebuf_t *SV_BroadcastDest (void)
{
	return &sv.datagram;
}
#endif


/*
===============================================================================

	BUILT-IN FUNCTIONS

===============================================================================
*/

#ifndef H2W
/* Quake's progs: Ironwail's PF_GetStringArg and PF_VarString (pr_cmds.c,
 * d5979e28), so the 2021 rerelease's "$qc_*" keys print their text and its
 * {} / {N} placeholders take the arguments after the format (#1291).  With
 * no rerelease table loaded every string passes through as Quake 1.06's
 * did.  The 1024-byte buffer is Ironwail's; past 255 it warns, as there. */
static const char *PF_QuakeStringArg (int idx, void *userdata)
{
	if (userdata)
		idx += *(int *)userdata;
	if (idx < 0 || idx >= pr_argc)
		return "";
	return LOC_GetString (G_STRING(OFS_PARM0 + idx * 3));
}

static char *PF_QuakeVarString (int first)
{
	int		i;
	static char	out[1024];
	const char	*format;
	size_t		s;

	out[0] = 0;
	s = 0;

	if (first >= pr_argc)
		return out;

	format = LOC_GetString (G_STRING(OFS_PARM0 + first * 3));
	if (LOC_HasPlaceholders (format))
	{
		int offset = first + 1;
		s = LOC_Format (format, PF_QuakeStringArg, &offset, out, sizeof(out));
	}
	else
	{
		for (i = first; i < pr_argc; i++)
		{
#ifdef PR_EXEC_LIVE
			s = VM_AppendString (out, sizeof(out), s, LOC_GetString (G_STRING(OFS_PARM0 + i * 3)));
#else
			s = q_strlcat (out, LOC_GetString (G_STRING(OFS_PARM0 + i * 3)), sizeof(out));
#endif
			if (s >= sizeof(out))
			{
				Con_Printf ("PF_VarString: overflow (string truncated)\n");
				return out;
			}
		}
	}
	if (s > 255)
		Con_DPrintf ("PF_VarString: %i characters exceeds standard limit of 255 (max = %d).\n",
			     (int) s, (int)(sizeof(out) - 1));
	return out;
}
#endif

static char *PF_VarString (int	first)
{
	int		i;
	static char out[256];
#ifdef PR_EXEC_LIVE
	size_t used = 0;
#endif

#ifndef H2W
	if (PF_QuakeProgs ())
		return PF_QuakeVarString (first);
#endif
	out[0] = 0;
	for (i = first; i < pr_argc; i++)
	{
#ifdef PR_EXEC_LIVE
		used = VM_AppendString (out, sizeof(out), used, G_STRING(OFS_PARM0 + i * 3));
		if (used >= sizeof(out))
#else
		if ( q_strlcat(out, G_STRING((OFS_PARM0+i*3)), sizeof(out)) >= sizeof(out) )
#endif
		{
			Con_Printf("%s: overflow (string truncated)\n", __thisfunc__);
			break;
		}
	}
	return out;
}


/*
=================
PF_error

This is a TERMINAL error, which will kill off the entire server.
Dumps self.

error(value)
=================
*/
static void PF_error (void)
{
	char	*s;
	edict_t	*ed;

	s = PF_VarString(0);
	Con_Printf ("======SERVER ERROR in %s:\n%s\n",
			PR_GetString(pr_xfunction->s_name), s);
	ed = PROG_TO_EDICT(*sv_globals.self);
	ED_Print (ed);

	Host_Error ("Program error");
}

/*
=================
PF_objerror

Dumps out self, then an error message.  The program is aborted and self is
removed, but the level can continue.

objerror(value)
=================
*/
static void PF_objerror (void)
{
	char	*s;
	edict_t	*ed;

	s = PF_VarString(0);
	Con_Printf ("======OBJECT ERROR in %s:\n%s\n",
			PR_GetString(pr_xfunction->s_name), s);
	ed = PROG_TO_EDICT(*sv_globals.self);
	ED_Print (ed);
	ED_Free (ed);

	Host_Error ("Program error");
}


/*
==============
PF_makevectors

Writes new values for v_forward, v_up, and v_right based on angles
makevectors(vector)
==============
*/
static void PF_makevectors (void)
{
	AngleVectors (G_VECTOR(OFS_PARM0), *sv_globals.v_forward, *sv_globals.v_right, *sv_globals.v_up);
}

/*
=================
PF_setorigin

This is the only valid way to move an object without using the physics
of the world (setting velocity and waiting).  Directly changing origin
will not set internal links correctly, so clipping would be messed up.

This should be called when an object is spawned, and then only if it is
teleported.

setorigin (entity, origin)
=================
*/
static void PF_setorigin (void)
{
	edict_t	*e;
	float	*org;

	e = G_EDICT(OFS_PARM0);
	org = G_VECTOR(OFS_PARM1);
	VectorCopy (org, e->v.origin);
	SV_LinkEdict (e, false);
}


static void SetMinMaxSize (edict_t *e, float *minvec, float *maxvec, qboolean rotate)
{
#ifdef PR_EXEC_LIVE
	(void)rotate;	/* Rotation is disabled in the original too. */
	if (!VM_SetBounds (minvec, maxvec, e->v.mins, e->v.maxs, e->v.size))
		PR_RunError ("backwards mins/maxs");
#else
	float	*angles;
	vec3_t	rmin, rmax;
	float	bounds[2][3];
	float	xvector[2], yvector[2];
	float	a;
	vec3_t	base, transformed;
	int		i, j, k, l;

	for (i = 0; i < 3; i++)
	{
		if (minvec[i] > maxvec[i])
			PR_RunError ("backwards mins/maxs");
	}

	rotate = false;		// FIXME: implement rotation properly again

	if (!rotate)
	{
		VectorCopy (minvec, rmin);
		VectorCopy (maxvec, rmax);
	}
	else
	{
	// find min / max for rotations
		angles = e->v.angles;

		a = angles[1]/180 * M_PI;

		xvector[0] = cos(a);
		xvector[1] = sin(a);
		yvector[0] = -sin(a);
		yvector[1] = cos(a);

		VectorCopy (minvec, bounds[0]);
		VectorCopy (maxvec, bounds[1]);

		rmin[0] = rmin[1] = rmin[2] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
		rmax[0] = rmax[1] = rmax[2] = -9999999;

		for (i = 0; i <= 1; i++)
		{
			base[0] = bounds[i][0];
			for (j = 0; j <= 1; j++)
			{
				base[1] = bounds[j][1];
				for (k = 0; k <= 1; k++)
				{
					base[2] = bounds[k][2];

				// transform the point
					transformed[0] = xvector[0]*base[0] + yvector[0]*base[1];
					transformed[1] = xvector[1]*base[0] + yvector[1]*base[1];
					transformed[2] = base[2];

					for (l = 0; l < 3; l++)
					{
						if (transformed[l] < rmin[l])
							rmin[l] = transformed[l];
						if (transformed[l] > rmax[l])
							rmax[l] = transformed[l];
					}
				}
			}
		}
	}

// set derived values
	VectorCopy (rmin, e->v.mins);
	VectorCopy (rmax, e->v.maxs);
	VectorSubtract (maxvec, minvec, e->v.size);
#endif

	SV_LinkEdict (e, false);
}

/*
=================
PF_setsize

the size box is rotated by the current angle

setsize (entity, minvector, maxvector)
=================
*/
static void PF_setsize (void)
{
	edict_t	*e;
	float	*minvec, *maxvec;

	e = G_EDICT(OFS_PARM0);
	minvec = G_VECTOR(OFS_PARM1);
	maxvec = G_VECTOR(OFS_PARM2);
	SetMinMaxSize (e, minvec, maxvec, false);
}

/* Both kinds of dedicated server need the name and wire index, but not
 * the renderer's model. The desktop -dedicated path never initializes GL.
 * World and inline collision models are loaded separately by SV_SpawnServer. */
static void PF_CacheModel (int index, const char *name)
{
	sv.model_precache[index] = name;
#ifndef SERVERONLY
	if (!isDedicated)
		sv.models[index] = Mod_ForNamePlaceholder (name);
#endif
}

/*
=================
PF_setmodel

setmodel(entity, model)
=================
*/
static void PF_setmodel (void)
{
	int		i;
	const char	*m, **check;
	qmodel_t	*mod;
	edict_t		*e;

	e = G_EDICT(OFS_PARM0);
	m = G_STRING(OFS_PARM1);

// check to see if model was properly precached
#ifdef PR_EXEC_LIVE
	i = VM_CacheSlot (sv.model_precache, MAX_MODELS, m);
	check = sv.model_precache + i;
#else
	for (i = 0, check = sv.model_precache;
	     i < MAX_MODELS && *check; i++, check++)
	{
		if (!strcmp(*check, m))
			break;
	}
#endif

	if (i >= MAX_MODELS || !*check)
	{
		Con_Printf ("no precache: %s\n", m);
		return;
	}

	e->v.model = PR_SetEngineString(*check);
	e->v.modelindex = i; //SV_ModelIndex (m);

	/* Hexen II applies mod->mins/maxs to EVERY model type, alias included, so
	 * the loader's box is the entity's physics box until the progs calls
	 * setsize(). Dedicated and listen servers disagree about what that box
	 * is for a .mdl: on a dedicated server sv.models[] stays NULL for
	 * progs-precached models and the vec3_origin branch below runs, giving
	 * '0 0 0' where a listen server gives the mesh extents padded by 10.
	 * A model that is missing altogether now takes the same route on the
	 * listen server, with the placeholder box's extents rather than the
	 * absent mesh's -- it used to be a Sys_Error, so nothing regresses.
	 * Latent either way, because stock gamecode always calls setsize()
	 * after setmodel().  Do not "reconcile" the two without checking real
	 * mod behaviour first --
	 * see docs/SrcNotes.txt, "Alias model bounds: h2ded vs. the listen
	 * server" (uhexen2-3coq). */
	mod = sv.models[ (int)e->v.modelindex];	// Mod_ForName (m, true);

	/* Quake's exploding boxes take their box from an external .bsp, which
	 * a dedicated server has not loaded. */
	if (!mod && PF_QuakeProgs () && !q_strcasecmp (COM_FileGetExtension (m), "bsp"))
		mod = Mod_ForName (m, false);

	/* Original Quake gives alias models a fixed box until setsize, not
	 * Hexen II's padded render bounds. Dedicated servers don't load MDLs. */
	if (PF_QuakeProgs () && (mod ? mod->type == mod_alias : !q_strcasecmp (COM_FileGetExtension (m), "mdl")))
	{
		vec3_t mins = {-16, -16, -16}, maxs = {16, 16, 16};
		SetMinMaxSize (e, mins, maxs, true);
		return;
	}

	if (mod)
		SetMinMaxSize (e, mod->mins, mod->maxs, true);
	else
		SetMinMaxSize (e, vec3_origin, vec3_origin, true);
}

static void PF_setpuzzlemodel (void)
{
	int		i;
	const char	*m, **check;
	qmodel_t	*mod;
	edict_t		*e;

	e = G_EDICT(OFS_PARM0);
	m = G_STRING(OFS_PARM1);

	m = va ("models/puzzle/%s.mdl", m);
// check to see if model was properly precached
#ifdef PR_EXEC_LIVE
	i = VM_CacheSlot (sv.model_precache, MAX_MODELS, m);
	check = sv.model_precache + i;
#else
	for (i = 0, check = sv.model_precache;
	     i < MAX_MODELS && *check; i++, check++)
	{
		if (!strcmp(*check, m))
			break;
	}
#endif

	if (i >= MAX_MODELS)
	{
		PR_RunError ("%s: overflow", __thisfunc__);
	}
	else
	{
		if (!*check)
		{
			Con_Printf("NO PRECACHE FOR PUZZLE PIECE: %s\n", m);
			m = (const char *)Hunk_Strdup(m, "puzzlemodel");
			PF_CacheModel (i, m);
			e->v.model = PR_SetEngineString(m);
		}
		else
		{
			e->v.model = PR_SetEngineString(*check);
		}

		e->v.modelindex = i;	//SV_ModelIndex (m);

		mod = sv.models[ (int)e->v.modelindex];	// Mod_ForName (m, true);

		if (mod)
			SetMinMaxSize (e, mod->mins, mod->maxs, true);
		else
			SetMinMaxSize (e, vec3_origin, vec3_origin, true);
	}
}

/* misc_modelpimp spawnflags.  1-8 are Inky's originals and pick which effects
 * the controller grants, and nothing else grants them: no glow without 4, no
 * spin without 1.  16 and 64 refine them; 32 is accepted and changes nothing.
 *
 * Every effect reaches the shared model, because the controller itself is
 * EF_NODRAW and never drawn: what a mapper sees is the other entities using
 * that model.  That is how Inky's PimpModel worked -- it wrote every bit to the
 * target model, and cleared the glow when bit 4 was off -- and what shipped
 * content is built for: SoT puts a hidden controller down to light, spin or
 * bob every map-placed misc_model sharing a model.  16 keeps glow and light
 * (not motion) on the controller instead, drawn at its origin (#518, #522).
 *
 * 32 once opted spin and float into the sharing glow already had, when they
 * stayed on the controller by default.  Kept on the controller, they reached
 * nothing drawn, which is how a spawnflags-1 controller came to "ignore" spin
 * (#277); now they are always shared.  uhexen2-nna4; contract uhexen2-oq0a. */
#define	PIMP_SF_SPIN		1	/* grant EF_SPIN */
#define	PIMP_SF_FLOAT		2	/* grant EF_FLOAT */
#define	PIMP_SF_GLOW		4	/* grant EF_GLOW (orb) -- the only way to get one */
#define	PIMP_SF_ILLUMINATE	8	/* grant EF_ILLUMINATE (cast light) */
#define	PIMP_SF_SELFONLY	16	/* keep glow/light on this entity only */
#define	PIMP_SF_SHAREMOTION	32	/* no-op: spin/float are always shared */
#define	PIMP_SF_NODLIGHT	64	/* cast no dynamic light (see XF_NO_DLIGHT) */
#define	PIMP_SF_ENVMAP		128	/* reflect the skybox under r_skychrome (XF_ENVMAP, #31) */

/*
=================
PF_pimpmodel

Modify model properties at runtime (Inky's extension)
pimpmodel(entity reference, vector glow_color)

Returns: float (1 on success, 0 on failure)
=================
*/
#if !defined(H2W)
/* Whether the server precached this name.  Both PF_pimpmodel bodies ask it,
 * so the client and h2ded give the QC the same answer (#801); mod_known alone
 * would not, since it keeps names from earlier maps.  Index 0 is the ""
 * placeholder.  Not SV_ModelIndex, which prints a line per miss, and a
 * controller re-pimps every wait. */
static qboolean PF_PimpModelPrecached (const char *name)
{
#ifdef PR_EXEC_LIVE
	return VM_Cached (sv.model_precache + 1, MAX_MODELS - 1, name);
#else
	int	i;

	for (i = 1; i < MAX_MODELS && sv.model_precache[i]; i++)
	{
		if (!strcmp(sv.model_precache[i], name))
			return true;
	}
	return false;
#endif
}

/* Renderer-only: pimp_override_t and the EF_* trail flags live in gl_model.h,
 * which SERVERONLY builds replace with sv_model.h.  See the stub below for what
 * h2ded does with the call instead. */
#ifndef SERVERONLY
#ifdef PR_EXEC_LIVE
struct vm_effects {
	int spin, floating, glow, light, no_dlight, envmap, skins;
};
struct vm_override {
	int extra, shared, self_orb, self_light, flags, trail, reupload, share_glow;
};
void VM_ModelEffects (const struct vm_effects *, int, int, int, int, struct vm_override *);
float VM_GlowColor (const float *, float, float *);
#endif
static void PF_pimpmodel (void)
{
	edict_t	*ref_ent;
	qmodel_t	*mod;
	const char	*model_name;
	float	*glow_color;
	float	abslight, health, max_health;
	float	*view_ofs;
	int		new_flags;
	int		spawnflags;
	int		entnum;
	pimp_override_t	*pimp;

	ref_ent = G_EDICT(OFS_PARM0);
	model_name = ref_ent->v.model ? PR_GetString(ref_ent->v.model) : "";
	if (isDedicated)
	{
		/* As on h2ded, answer from this map's precache alone. */
		G_FLOAT(OFS_RETURN) = model_name[0] && PF_PimpModelPrecached(model_name);
		return;
	}
	glow_color = G_VECTOR(OFS_PARM1);

	/* Per-entity overrides instead of modifying the shared model.  A call
	 * that fails below -- empty name, unprecached model -- clears the whole
	 * slot, so an earlier call's override cannot stay active on an entity
	 * this call refused (r37 audit); the self-only list notices the cleared
	 * active/self flags and drops the entry (#522).  A call that succeeds
	 * rewrites the slot exactly as before: trail_flags only when new_flags
	 * is nonzero, so a re-pimp without flags keeps an earlier trail. */
	entnum = NUM_FOR_EDICT(ref_ent);
	pimp = R_GetPimpOverride(entnum);
	if (!pimp)
	{
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}
	pimp->self_orb = pimp->self_light = false;

	/* An empty name is no model, the same as offset 0: setmodel(e, "") and
	 * any compiled "" literal give a nonzero offset, and Mod_FindName("")
	 * is a Sys_Error (#798). */
	if (!model_name[0])
	{
		memset (pimp, 0, sizeof(*pimp));
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}

	/* Only a model this map precached, looked up without allocating.
	 * Mod_FindName never returns NULL: for a name nothing precached it
	 * allocates a mod_known slot that never loads, and enough of them is
	 * Sys_Error("mod_numknown == MAX_MOD_KNOWN").  Precaching enters the
	 * name in mod_known, so every precached model is unaffected (#801). */
	mod = PF_PimpModelPrecached(model_name) ? Mod_FindExisting(model_name) : NULL;
	if (!mod)
	{
		Con_DPrintf("%s: model %s not precached\n", __thisfunc__, model_name);
		memset (pimp, 0, sizeof(*pimp));
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}

	pimp->active = true;

	/* Start with model defaults */
	pimp->ex_flags = mod->ex_flags;
	memcpy(pimp->glow_settings, mod->glow_settings, sizeof(pimp->glow_settings));

	/* Get entity properties */
	new_flags = (int)ref_ent->v.flags;	/* preset effects to override mdl flags */
	abslight = ref_ent->v.abslight;		/* glow alpha */
	health = ref_ent->v.health;		/* glow radius */
	max_health = ref_ent->v.max_health;	/* light radius */
	view_ofs = ref_ent->v.view_ofs;		/* glow offset (x y z) */
	spawnflags = (int)ref_ent->v.spawnflags;

#ifdef PR_EXEC_LIVE
	{
		static const struct vm_effects effects = {
			EF_SPIN, EF_FLOAT, EF_GLOW, EF_ILLUMINATE, XF_NO_DLIGHT, XF_ENVMAP,
			EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS
		};
		struct vm_override plan;
		VM_ModelEffects (&effects, spawnflags, mod->ex_flags, mod->orig_flags, new_flags, &plan);
		pimp->ex_flags = plan.extra;
		pimp->self_orb = plan.self_orb;
		pimp->self_light = plan.self_light;
		VectorCopy (ref_ent->v.origin, pimp->origin);
		pimp->model = mod;
		if (pimp->self_orb || pimp->self_light)
			R_AddPimpSelfOnly (entnum);
		mod->flags = plan.flags;
		if (plan.reupload)
			Mod_ReuploadAliasSkins (mod);
		if (new_flags)
		{
			pimp->trail_flags = plan.trail;
			pimp->trail_override = true;
		}
		pimp->glow_settings[COLOR_A] = VM_GlowColor (glow_color, abslight, &pimp->glow_settings[COLOR_R]);
		VectorCopy (view_ofs, &pimp->glow_settings[ORB_OFFSET_X]);
		pimp->glow_settings[ORB_RADIUS] = health;
		pimp->glow_settings[LIGHT_RADIUS] = max_health;
		pimp->glow_settings[LIGHT_STYLE] = atoi (ED_GetProperty(ref_ent, "style"));
		mod->ex_flags |= plan.shared;
		if (plan.share_glow)
			memcpy (mod->glow_settings, pimp->glow_settings, sizeof(mod->glow_settings));
	}
#else
	/* Apply spawnflags to per-entity ex_flags */
	if (spawnflags & PIMP_SF_SPIN)
		pimp->ex_flags |= EF_SPIN;
	if (spawnflags & PIMP_SF_FLOAT)
		pimp->ex_flags |= EF_FLOAT;
	if (spawnflags & PIMP_SF_GLOW)
		pimp->ex_flags |= EF_GLOW;
	if (spawnflags & PIMP_SF_ILLUMINATE)
		pimp->ex_flags |= EF_ILLUMINATE;
	if (spawnflags & PIMP_SF_NODLIGHT)
		pimp->ex_flags |= XF_NO_DLIGHT;
	if (spawnflags & PIMP_SF_ENVMAP)
		pimp->ex_flags |= XF_ENVMAP;

	/* A self-only orb stays on the controller, and Inky's controllers have
	 * effects exactly EF_NODRAW, which SV_WriteEntitiesToClient never sends:
	 * the client has no entity to draw it on, so it never drew.  The renderer
	 * draws it from here instead, at the controller's origin.  Not for a
	 * shared orb (4 without 16): its siblings draw it, and an extra one at
	 * the controller would change every SoT map.  Assigned on every call,
	 * since a re-pimp reuses the slot.  #518
	 *
	 * A self-only cast light is dark for the same reason, so the client
	 * lights it from here too (CL_PimpSelfLights).  Registered even with
	 * spawnflag 64: XF_NO_DLIGHT is applied where the light is allocated,
	 * as it is for a visible entity.  #522 */
	pimp->self_orb = (spawnflags & (PIMP_SF_GLOW | PIMP_SF_SELFONLY))
			== (PIMP_SF_GLOW | PIMP_SF_SELFONLY);
	pimp->self_light = (spawnflags & (PIMP_SF_ILLUMINATE | PIMP_SF_SELFONLY))
			== (PIMP_SF_ILLUMINATE | PIMP_SF_SELFONLY);
	VectorCopy (ref_ent->v.origin, pimp->origin);
	pimp->model = mod;
	if (pimp->self_orb || pimp->self_light)
		R_AddPimpSelfOnly (entnum);

	/* Per-map shared write to mod->flags so every entity using this
	 * model on the current map sees the override (Komi / Shanjaq
	 * design — modder confirmed misc_modelpimp is per-map).  Safe
	 * against cross-map bleed because R_NewMap calls
	 * Mod_RestoreAliasModelDefaults to roll back to the load-time
	 * snapshot before any new pimpmodel calls fire.
	 *
	 * Per Inky's design, misc_modelpimp ADDS trail effects to the
	 * shared model — it does NOT strip existing MDL flags.  Start
	 * from the snapshot (orig_flags) and OR in only the trail bits
	 * the QC asked for.  This preserves EF_ROTATE / EF_MIP_MAP etc.
	 * from the MDL header even when misc_modelpimp doesn't set its
	 * QC `flags` field, and matches the FlagFriendlyNames[25] list
	 * in misc_modelpimp.hc which describes additive effects only.
	 * uhexen2-oq0a / regression fix uhexen2-oq0a-followup. */
	mod->flags = mod->orig_flags | (new_flags & 0x01ffffff);

	/* If pimpmodel just changed one of the three flags Mod_LoadAllSkins
	 * reads to pick a tex_mode, the skin on the GPU no longer matches
	 * what the renderer is about to assume about it -- re-upload.
	 *
	 * This used to test EF_HOLEY alone, which left the other two modes
	 * broken in shipped content: SoT grants EF_TRANSPARENT (4096) to
	 * cndl.mdl, waterfall.mdl, waterfall_90.mdl, crown.mdl, ray3.mdl,
	 * elipse.mdl and flame7_violet.mdl across cathedral / courtyard /
	 * keep / palace / winter.  Those took the EF_TRANSPARENT branch in
	 * R_DrawAliasModel -- GL_BLEND on, force_opaque_alpha 0 -- against a
	 * skin still uploaded opaque, so alpha was 255 everywhere and the
	 * per-texel translucency the mapper asked for never appeared.
	 *
	 * Symmetric with the restore side in Mod_RestoreAliasModelDefaults.
	 * uhexen2-mr2l. */
	if ((mod->flags ^ mod->orig_flags)
	    & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS))
		Mod_ReuploadAliasSkins(mod);

	/* Keep the per-entity trail_flags override too as a more-specific
	 * layer on top of the shared mod->flags write.  R_GetEntityModelFlags
	 * prefers this when present, so a single entity can deviate from
	 * the model-wide override.  Only set when explicit (new_flags != 0)
	 * — flags=0 is captured by the shared write above. */
	if (new_flags != 0)
	{
		pimp->trail_flags = (mod->flags & ~(EF_ROCKET | EF_GRENADE | EF_GIB | EF_ROTATE |
				EF_TRACER | EF_ZOMGIB | EF_TRACER2 | EF_TRACER3 |
				EF_FIREBALL | EF_ICE | EF_MIP_MAP | EF_SPIT |
				EF_TRANSPARENT | EF_SPELL | EF_HOLEY |
				EF_SPECIAL_TRANS | EF_FACE_VIEW | EF_VORP_MISSILE |
				EF_SET_STAFF | EF_MAGICMISSILE | EF_BONESHARD |
				EF_SCARAB | EF_ACIDBALL | EF_BLOODSHOT |
				EF_MIP_MAP_FAR)) | (new_flags & 0x01ffffff);
		pimp->trail_override = true;
	}

	/* Apply glow settings to per-entity override.  A colour alone grants
	 * nothing: it tints the orb of 4 or the light of 8.  Inferring an orb
	 * from it (removed, #277) put one on every spawnflags-0/1 controller
	 * with a colour, SoT's 33 spinning puzzle keys among them, which Inky's
	 * PimpModel never drew. */
	if (glow_color[0] > 1 || glow_color[1] > 1 || glow_color[2] > 1)
	{
		pimp->glow_settings[COLOR_R] = glow_color[0] / 255.0f;
		pimp->glow_settings[COLOR_G] = glow_color[1] / 255.0f;
		pimp->glow_settings[COLOR_B] = glow_color[2] / 255.0f;
	}
	else if (glow_color[0] != 0 || glow_color[1] != 0 || glow_color[2] != 0)
	{
		pimp->glow_settings[COLOR_R] = glow_color[0];
		pimp->glow_settings[COLOR_G] = glow_color[1];
		pimp->glow_settings[COLOR_B] = glow_color[2];
	}
	/* else (color '0 0 0'): keep model defaults */

	pimp->glow_settings[COLOR_A] = (abslight != 0.0f) ? abslight : 0.75f;
	pimp->glow_settings[ORB_OFFSET_X] = view_ofs[0];
	pimp->glow_settings[ORB_OFFSET_Y] = view_ofs[1];
	pimp->glow_settings[ORB_OFFSET_Z] = view_ofs[2];
	pimp->glow_settings[ORB_RADIUS] = health;
	pimp->glow_settings[LIGHT_RADIUS] = max_health;
	pimp->glow_settings[LIGHT_STYLE] = atoi(ED_GetProperty(ref_ent, "style"));

	/* Propagate EF_GLOW + EF_ILLUMINATE + glow_settings to the shared
	 * model so every entity using this model on the current map sees
	 * the same orb / cast-light.  Required by SoT-style mods where a
	 * hidden misc_modelpimp drives lighting on all map-placed
	 * misc_models sharing the model — each sibling allocates its own
	 * dlight at its own position (e.g. demo1 intro: 6 display items
	 * each emit white cast-light at their own location, with the
	 * misc_modelpimp controller acting as the per-map signal).
	 *
	 * - SPIN/FLOAT are shared too, below, regardless of 16.
	 * - ILLUMINATE propagation does stack dlights when many siblings
	 *   share the model; modder accepts this — the misc_modelpimp
	 *   spawnflag exists specifically to bring siblings into the
	 *   lighting set, so dlight count scales with intent.
	 * - glow_settings overwritten unconditionally when EF_GLOW or
	 *   EF_ILLUMINATE is in play (both share the same gs[] layout for
	 *   color / radius / offset / style).  Engine defaults like
	 *   i_btmana's red PULSE_STYLE are preserved across maps via the
	 *   Mod_RestoreAliasModelDefaults snapshot.
	 *   uhexen2-oq0a / regression fix uhexen2-oq0a-followup. */
	if (!(spawnflags & PIMP_SF_SELFONLY))
	{
		mod->ex_flags |= (pimp->ex_flags & (EF_GLOW | EF_ILLUMINATE | XF_NO_DLIGHT | XF_ENVMAP));
		if (pimp->ex_flags & (EF_GLOW | EF_ILLUMINATE))
		{
			memcpy(mod->glow_settings, pimp->glow_settings,
			       sizeof(mod->glow_settings));
		}
	}

	/* Motion is shared whatever 16 says.  On the controller alone it is
	 * invisible -- the controller is EF_NODRAW -- so keeping it there
	 * turned spawnflag 1 into a no-op for every map (#277), and a 4 + 16
	 * controller sitting on the prop it spins still wants the prop to
	 * turn.  Only the bits the spawnflags grant: an EF_SPIN another
	 * controller already shared is not this one's to retract. */
	mod->ex_flags |= (pimp->ex_flags & (EF_SPIN | EF_FLOAT));
#endif

	G_FLOAT(OFS_RETURN) = 1;
}
#else
/*
Everything the client's PF_pimpmodel does is render state: per-entity glow and
trail overrides, and the shared model flags the renderer reads back.  A
dedicated server has none of it and needs none of it -- but it does have to
answer the call, because the QC branches on the return value and SoT's
misc_modelpimper.hc calls it during spawn.  Leaving slot #111 as PF_Fixme meant
"unimplemented builtin" and then Host_Error, which is why h2ded could not load
Storm Over Thyrion at all (uhexen2-ti8y).

Same shape as set_extra_flags (#107) and set_fx_color (#108), which have always
compiled under SERVERONLY with their renderer writes gated out.  The branches
worth keeping are the client's early-outs: no model (offset 0 or an empty
string, #798) and a name this map never precached (#801), so the value the QC
sees does not depend on which build answered.  Mod_FindName() is deliberately
not called: on this side it allocates an entry for a model the server may
never load, and Host_Error()s if the table is full, which would turn a
cosmetic builtin back into the abort this fixes.
*/
static void PF_pimpmodel (void)
{
	edict_t	*ref_ent = G_EDICT(OFS_PARM0);
	const char	*model_name;

	model_name = ref_ent->v.model ? PR_GetString(ref_ent->v.model) : "";
	G_FLOAT(OFS_RETURN) = model_name[0] && PF_PimpModelPrecached(model_name);
}
#endif
#endif /* !H2W */

#ifdef H2W
static qboolean PF_SuppressPrint (int level)
{
#ifdef PR_EXEC_LIVE
	return VM_SuppressPrint (spartanPrint.integer, level, PRINT_HIGH);
#else
	return spartanPrint.integer && level < PRINT_HIGH;
#endif
}
#endif

/* HexenWorld inserts a print level before the first string. */
static void PF_bprint (void)
{
#ifdef H2W
	int level = G_FLOAT(OFS_PARM0);
	const char *s = PF_VarString (1);
	if (!PF_SuppressPrint (level))
		SV_BroadcastPrintf (level, "%s", s);
#else
	SV_BroadcastPrintf ("%s", PF_VarString (0));
#endif
}

static client_t *PF_PrintClient (int entnum)
{
#ifdef PR_EXEC_LIVE
	int index = VM_ClientIndex (entnum, SV_MAXCLIENTS);
	if (index >= 0)
		return &svs.clients[index];
	Con_Printf ("tried to sprint to a non-client\n");
	return NULL;
#else
	if (entnum < 1 || entnum > SV_MAXCLIENTS)
	{
		Con_Printf ("tried to sprint to a non-client\n");
		return NULL;
	}
	return &svs.clients[entnum-1];
#endif
}

/*
=================
PF_sprint

single print to a specific client

sprint(clientent, value)
=================
*/
static void PF_sprint (void)
{
	int entnum = G_EDICTNUM(OFS_PARM0);
#ifdef H2W
	int level = G_FLOAT(OFS_PARM1);
	const char *s = PF_VarString (2);
#else
	const char *s = PF_VarString (1);
#endif
	client_t *client = PF_PrintClient (entnum);

	if (!client)
		return;
#ifdef H2W
	if (!PF_SuppressPrint (level))
		SV_ClientPrintf (client, level, "%s", s);
#else
	MSG_WriteChar (&SV_NETMSG(client), svc_print);
	MSG_WriteString (&SV_NETMSG(client), s);
#endif
}

#ifdef H2W
/*
=================
PF_name_print

print player's name

name_print(to, level, who)
=================
*/
static void PF_name_print (void)
{
	int idx, style;

	idx = (int) G_EDICTNUM(OFS_PARM2);
	style = (int) G_FLOAT(OFS_PARM1);

	if (PF_SuppressPrint (style))
		return;

	if (idx < 1 || idx > SV_MAXCLIENTS)
		PR_RunError ("%s: unexpected index %d", __thisfunc__, idx);

	if ((int)G_FLOAT(OFS_PARM0) == MSG_BROADCAST)
	{/* broadcast message--send like bprint, print it out on server too. */
		client_t	*cl;
		int			i;

		Sys_Printf("%s", svs.clients[idx - 1].name);

		for (i = 0, cl = svs.clients; i < SV_MAXCLIENTS; i++, cl++)
		{
#ifdef PR_EXEC_LIVE
			int recipient = VM_PrintRecipient (style, cl->messagelevel, cl->state, cs_spawned);
			if (!recipient)
				continue;
			if (recipient == 1)
			{
				MSG_WriteByte (&SV_NETMSG(cl), svc_print);
				MSG_WriteByte (&SV_NETMSG(cl), style);
				MSG_WriteString (&SV_NETMSG(cl), svs.clients[idx - 1].name);
				continue;
			}
#else
			if (style < cl->messagelevel)
				continue;
			if (cl->state != cs_spawned)
			{//should i be checking cs_connected too?
				if (cl->state)
				{//not fully in so won't know name yet, explicitly say the name
					MSG_WriteByte (&SV_NETMSG(cl), svc_print);
					MSG_WriteByte (&SV_NETMSG(cl), style);
					MSG_WriteString (&SV_NETMSG(cl), svs.clients[idx - 1].name);
				}
				continue;
			}
#endif
			MSG_WriteByte (&SV_NETMSG(cl), svc_name_print);
			MSG_WriteByte (&SV_NETMSG(cl), style);
			//knows the name, send the index.
			MSG_WriteByte (&SV_NETMSG(cl), idx - 1);
		}
		return;
	}

	MSG_WriteByte (WriteDest(), svc_name_print);
	MSG_WriteByte (WriteDest(), style);
	MSG_WriteByte (WriteDest(), idx - 1);//heh, don't need a short here.
}


/*
=================
PF_print_indexed

print string from strings.txt

print_indexed(to, level, index)
=================
*/
static void PF_print_indexed (void)
{
	int idx, style;

	idx = (int) G_FLOAT(OFS_PARM2);
	style = (int) G_FLOAT(OFS_PARM1);

	if (PF_SuppressPrint (style))
		return;

	if (idx < 1 || idx > host_string_count)
	{
		PR_RunError ("%s: unexpected index %d (host_string_count: %d)",
					__thisfunc__, idx, host_string_count);
	}

	if ((int)G_FLOAT(OFS_PARM0) == MSG_BROADCAST)
	{/* broadcast message--send like bprint, print it out on server too. */
		client_t	*cl;
		int			i;

		Sys_Printf("%s", Host_GetString(idx - 1));

		for (i = 0, cl = svs.clients; i < SV_MAXCLIENTS; i++, cl++)
		{
#ifdef PR_EXEC_LIVE
			if (!VM_PrintRecipient (style, cl->messagelevel, cl->state, cs_spawned))
				continue;
#else
			if (style < cl->messagelevel)
				continue;
			if (!cl->state)
				continue;
#endif
			MSG_WriteByte (&SV_NETMSG(cl), svc_indexed_print);
			MSG_WriteByte (&SV_NETMSG(cl), style);
			MSG_WriteShort (&SV_NETMSG(cl), idx);
		}
		return;
	}

	MSG_WriteByte (WriteDest(), svc_indexed_print);
	MSG_WriteByte (WriteDest(), style);
	MSG_WriteShort (WriteDest(), idx);
}
#endif /* H2W */

/*
=================
PF_centerprint

single print to a specific client

centerprint(clientent, value)
=================
*/
static void PF_centerprint (void)
{
	int entnum = G_EDICTNUM(OFS_PARM0);
	const char *s = PF_VarString (1);
	client_t *client = PF_PrintClient (entnum);

	if (!client)
		return;

#ifndef H2W
	if (sv_enttrace_on)
		SV_EntTraceCenterprint (PROG_TO_EDICT (*sv_globals.self), s);
#endif
	MSG_WriteChar (&SV_NETMSG(client),svc_centerprint);
	MSG_WriteString (&SV_NETMSG(client), s);
}

#if defined(H2W)
/*
=================
PF_bcenterprint2

single print to all

bcenterprint2(value, value)
=================
*/
static void PF_bcenterprint2 (void)
{
	char		*s;
	client_t	*cl;
	int	i;

	s = PF_VarString(0);

	for (i = 0, cl = svs.clients; i < SV_MAXCLIENTS; i++, cl++)
	{
		if (!cl->state)
			continue;
		MSG_WriteByte (&SV_NETMSG(cl), svc_centerprint);
		MSG_WriteString (&SV_NETMSG(cl), s);
	}
}
#endif /* H2W */


/*
=================
PF_normalize

vector normalize(vector)
=================
*/
static void PF_normalize (void)
{
#ifdef PR_EXEC_LIVE
	VM_Normalize (G_VECTOR(OFS_PARM0), G_VECTOR(OFS_RETURN));
#else
	float	*value1;
	vec3_t	newvalue;
	double	new_temp;

	value1 = G_VECTOR(OFS_PARM0);

	/* using double here so that 64 bit/sse2 builds' precision matches that
	 * of x87 floating point.  from QuakeSpasm, patch by Eric Wasylishen.  */
	new_temp = VectorLengthDBL(value1);

	if (new_temp == 0)
		newvalue[0] = newvalue[1] = newvalue[2] = 0;
	else
	{
		new_temp = 1 / new_temp;
		newvalue[0] = value1[0] * new_temp;
		newvalue[1] = value1[1] * new_temp;
		newvalue[2] = value1[2] * new_temp;
	}

	VectorCopy (newvalue, G_VECTOR(OFS_RETURN));
#endif
}

/*
=================
PF_vlen

scalar vlen(vector)
=================
*/
static void PF_vlen (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_VLength (G_VECTOR(OFS_PARM0), false);
#else
	float	*value1;
	double	new_temp;

	value1 = G_VECTOR(OFS_PARM0);

	/* using double here so that 64 bit/sse2 builds' precision matches that
	 * of x87 floating point.  from QuakeSpasm, patch by Eric Wasylishen.  */
	new_temp = VectorLengthDBL(value1);

	G_FLOAT(OFS_RETURN) = new_temp;
#endif
}

/*
=================
PF_vhlen

scalar vhlen(vector)
=================
*/
static void PF_vhlen (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_VLength (G_VECTOR(OFS_PARM0), true);
#else
	float	*value1;
	double	new_temp;

	value1 = G_VECTOR(OFS_PARM0);

	/* using double here so that 64 bit/sse2 builds' precision matches that
	 * of x87 floating point.  from QuakeSpasm, patch by Eric Wasylishen.  */
	new_temp = (double)value1[0] * (double)value1[0] +
		   (double)value1[1] * (double)value1[1];
	new_temp = sqrt(new_temp);

	G_FLOAT(OFS_RETURN) = new_temp;
#endif
}

/*
=================
PF_vectoyaw

float vectoyaw(vector)
=================
*/
static void PF_vectoyaw (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Yaw (G_VECTOR(OFS_PARM0));
#else
	float	*value1;
	float	yaw;

	value1 = G_VECTOR(OFS_PARM0);

	if (value1[1] == 0 && value1[0] == 0)
		yaw = 0;
	else
	{
		yaw = (int) (atan2(value1[1], value1[0]) * 180 / M_PI);
		if (yaw < 0)
			yaw += 360;
	}

	G_FLOAT(OFS_RETURN) = yaw;
#endif
}

/*
=================
PF_vectoangles

vector vectoangles(vector)
=================
*/
static void PF_vectoangles (void)
{
#ifdef PR_EXEC_LIVE
	VM_Angles (G_VECTOR(OFS_PARM0), G_VECTOR(OFS_RETURN));
#else
	float	*value1;
	float	forward;
	float	yaw, pitch;

	value1 = G_VECTOR(OFS_PARM0);

	if (value1[1] == 0 && value1[0] == 0)
	{
		yaw = 0;
		if (value1[2] > 0)
			pitch = 90;
		else
			pitch = 270;
	}
	else
	{
		yaw = (int) (atan2(value1[1], value1[0]) * 180 / M_PI);
		if (yaw < 0)
			yaw += 360;

		forward = sqrt (value1[0]*value1[0] + value1[1]*value1[1]);
		pitch = (int) (atan2(value1[2], forward) * 180 / M_PI);
		if (pitch < 0)
			pitch += 360;
	}

	G_FLOAT(OFS_RETURN+0) = pitch;
	G_FLOAT(OFS_RETURN+1) = yaw;
	G_FLOAT(OFS_RETURN+2) = 0;
#endif
}

/*
=================
PF_Random

Returns a number from 0 <= num < 1

random()
=================
*/
/* Keep hwsv's original rolls and silent extension queries unless the
 * operator opts in. Before registration both numeric fields were zero. */
#ifdef H2W
cvar_t	sv_gameplayfix_random = {"sv_gameplayfix_random", "0", CVAR_ARCHIVE};
cvar_t	pr_checkextension = {"pr_checkextension", "0", CVAR_NONE};
#else
cvar_t	sv_gameplayfix_random = {"sv_gameplayfix_random", "1", CVAR_ARCHIVE};

/* Spike's master switch over QuakeC extension negotiation.  Ironwail's name
 * and default verbatim; 0 makes checkextension answer "no" to everything
 * including anything we might later advertise, which is the one place to reach
 * for when a mod misreads the answer.  uhexen2-a5nn.35 */
cvar_t	pr_checkextension = {"pr_checkextension", "1", CVAR_NONE};
#endif

/*
=================
PF_checkextension -- #130
float checkextension(string extname)

The server-side half of uhexen2-a5nn.35.  Same answer as the CSQC builtin in
pr_csqc.c and for the same reasons -- it records the question and returns 0,
because we advertise nothing and a name we cannot back is worse than no answer.
See the comment on PF_csqc_checkextension for why, including why Ironwail's one
advertised name does not carry over.

#130 RATHER THAN #99, WHICH IS THE DP/FTE NUMBER.  Hexen II spends #99 on
matchAngleToSlope, and every number near the end of the table already means
different things in different builds: #113 is PF_Fixme in the shipping build,
PF_cos under QUAKE2 and PF_name_print in HexenWorld, and H2W runs up to #120.
So there is no free slot that means one thing everywhere, and the number a mod
writes `= :N` against has to.  #130 opens a Hexenwail extension range above all
of Raven's numbering, with 114-129 left as padding so the gap reads as
deliberate and the next extension has somewhere obvious to go.
=================
*/
static void PF_checkextension (void)
{
	const char	*extname = G_STRING(OFS_PARM0);
	int		ext;

	if (!pr_checkextension.value)
	{
		/* Master switch off: do not even record the question. */
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}

	ext = PR_FindExtensionByName (extname);
	PR_ExtensionAsked (ext, extname);
	G_FLOAT(OFS_RETURN) = 0;
}

/*
=================
PR_RandomFloat

The distribution behind random() and the other rolling builtins.  Switchable
because correcting it changes every roll a mod makes, so a mod authored against
the old one can put it back.

  0  what this engine shipped before: rand() * (1.0 / RAND_MAX).  Closed on
     BOTH ends -- it returns exactly 0.0 and exactly 1.0 -- and its resolution
     follows RAND_MAX, which is 31 bits on glibc and 15 on MSVC.  So a mod gets
     a different grain of randomness depending on which build the player is
     running, and the common `floor(random() * n)` idiom yields n itself once
     every 32768 calls on Windows, indexing one past the end of whatever it was
     choosing from.

  1  Ironwail's: ((rand() & 0x7fff) + 0.5) / 0x8000.  Open on both ends, which
     is what this builtin has always documented ("Returns a number from
     0 < num < 1"), in 32768 equal buckets on every platform.

Note the 1.0 below is deliberately double, as it was before, so setting the
cvar to 0 restores the old values bit for bit rather than approximately.
=================
*/
static float PR_RandomFloat (void)
{
#ifdef PR_EXEC_LIVE
	return VM_Roll (rand(), RAND_MAX, sv_gameplayfix_random.value);
#else
	if (sv_gameplayfix_random.value)
		return (float) (((rand() & 0x7fff) + 0.5) * (1.0 / 0x8000));

	return (float) (rand() * (1.0 / RAND_MAX));
#endif
}

static void PF_random (void)
{
	float		num;

	num = PR_RandomFloat ();

	G_FLOAT(OFS_RETURN) = num;
}

/*
=================
PF_particle

particle(origin, color, count)
=================
*/
static void PF_particle (void)
{
	float		*org, *dir;
	float		color;
	float		count;

	org = G_VECTOR(OFS_PARM0);
	dir = G_VECTOR(OFS_PARM1);
	color = G_FLOAT(OFS_PARM2);
	count = G_FLOAT(OFS_PARM3);
	SV_StartParticle (org, dir, color, count);
}

/*
=================
PF_particle2

particle(origin, dmin, dmax, color, effect, count)
=================
*/
static void PF_particle2 (void)
{
	float		*org, *dmin, *dmax;
	float		color;
	float		count;
	float		effect;

	org = G_VECTOR(OFS_PARM0);
	dmin = G_VECTOR(OFS_PARM1);
	dmax = G_VECTOR(OFS_PARM2);
	color = G_FLOAT(OFS_PARM3);
	effect = G_FLOAT(OFS_PARM4);
	count = G_FLOAT(OFS_PARM5);
	SV_StartParticle2 (org, dmin, dmax, color, effect, count);
}

/*
=================
PF_particle3

particle(origin, box, color, effect, count)
=================
*/
static void PF_particle3 (void)
{
	float		*org, *box;
	float		color;
	float		count;
	float		effect;

	org = G_VECTOR(OFS_PARM0);
	box = G_VECTOR(OFS_PARM1);
	color = G_FLOAT(OFS_PARM2);
	effect = G_FLOAT(OFS_PARM3);
	count = G_FLOAT(OFS_PARM4);
	SV_StartParticle3 (org, box, color, effect, count);
}

/*
=================
PF_particle4

particle(origin, radius, color, effect, count)
=================
*/
static void PF_particle4 (void)
{
	float		*org;
	float		radius;
	float		color;
	float		count;
	float		effect;

	org = G_VECTOR(OFS_PARM0);
	radius = G_FLOAT(OFS_PARM1);
	color = G_FLOAT(OFS_PARM2);
	effect = G_FLOAT(OFS_PARM3);
	count = G_FLOAT(OFS_PARM4);
	SV_StartParticle4 (org, radius, color, effect, count);
}


#ifndef H2W
/* Sound names by source (quake_sound.h, #997, #1168): Quake's gamecode asks
 * for Quake's file under the private "quake:" name, Hexen II's gamecode for
 * the plain one, so a map can hold both copies of misc/secret.wav. */
static qboolean PR_SoundPrecached (const char *name)
{
	const int	limit = PR_MaxSounds ();
#ifdef PR_EXEC_LIVE
	return VM_Cached (sv.sound_precache, limit, name);
#else
	int		i;

	for (i = 0; i < limit && sv.sound_precache[i]; i++)
	{
		if (!strcmp (sv.sound_precache[i], name))
			return true;
	}
	return false;
#endif
}

static qboolean PR_QuakeSideSound (const char *samp)
{
	return QuakeSound_Wants (PR_InQuakeCode (), FS_QuakeMode () != FS_QUAKE_NONE, samp);
}

/* The precached name sound() and ambientsound() should play: the running
 * code's own game's copy, else the other game's if only that one was
 * precached (a sound one game precaches and the other plays), else samp
 * unchanged for the caller's "not precached" report. */
static const char *PR_SoundToPlay (const char *samp)
{
	static char	name[MAX_QPATH];
	char		quake[MAX_QPATH];

	if (!samp[0] || QuakeSound_IsQuake (samp) || FS_QuakeMode () == FS_QUAKE_NONE ||
	    !QuakeSound_Name (quake, sizeof(quake), samp))
		return samp;
#ifdef PR_EXEC_LIVE
	if (VM_UseQuakeSound (sv.sound_precache, PR_MaxSounds (), samp, quake, PR_QuakeSideSound (samp)))
	{
		q_strlcpy (name, quake, sizeof(name));
		return name;
	}
#else
	if (PR_QuakeSideSound (samp))
	{
		if (PR_SoundPrecached (quake) || !PR_SoundPrecached (samp))
		{
			q_strlcpy (name, quake, sizeof(name));
			return name;
		}
		return samp;
	}
	if (!PR_SoundPrecached (samp) && PR_SoundPrecached (quake))
	{
		q_strlcpy (name, quake, sizeof(name));
		return name;
	}
#endif
	return samp;
}
#else
#define PR_SoundToPlay(samp)	(samp)
#endif

/*
=================
PF_ambientsound

=================
*/
static void PF_ambientsound (void)
{
	const char	*samp, **check;
	float		*pos;
	float		vol, attenuation;
	int		i, soundnum;
	const int	limit = PR_MaxSounds ();

	pos = G_VECTOR (OFS_PARM0);
	samp = PR_SoundToPlay (G_STRING(OFS_PARM1));
	vol = G_FLOAT(OFS_PARM2);
	attenuation = G_FLOAT(OFS_PARM3);

// check to see if samp was properly precached
#ifdef PR_EXEC_LIVE
	soundnum = VM_CacheSlot (sv.sound_precache, limit, samp);
	check = sv.sound_precache + soundnum;
#else
	for (soundnum = 0, check = sv.sound_precache;
	     soundnum < limit && *check; soundnum++, check++)
	{
		if (!strcmp(*check, samp))
			break;
	}
#endif

	if (soundnum == limit || !*check)
	{
		Con_Printf ("no precache: %s\n", samp);
		return;
	}

// add an svc_spawnambient command to the level signon packet
	#ifndef H2W
	/* svc + 3*coord + soundnum (byte or short) + vol + attenuation = 11,
	 * rounded up.  uhexen2-z5wt. */
	SV_ReserveSignonSpace (16);
	#endif
	MSG_WriteByte (&sv.signon,svc_spawnstaticsound);
	for (i = 0; i < 3; i++)
		MSG_WriteCoord(&sv.signon, pos[i]);

	if (PR_ByteAmbientSound ())
		MSG_WriteByte (&sv.signon, soundnum);
	else
		MSG_WriteShort(&sv.signon, soundnum);

#ifdef PR_EXEC_LIVE
	MSG_WriteByte (&sv.signon, VM_SoundVolume (vol));
	MSG_WriteByte (&sv.signon, VM_SoundAttenuation (attenuation));
#else
	MSG_WriteByte (&sv.signon, vol*255);
	MSG_WriteByte (&sv.signon, attenuation*64);
#endif
}

/*
=================
PF_StopSound
stop ent's sound on this chan
=================
*/
static void PF_StopSound(void)
{
	int		channel;
	edict_t		*entity;

	entity = G_EDICT(OFS_PARM0);
	channel = G_FLOAT(OFS_PARM1);

#ifdef PR_EXEC_LIVE
	if (!VM_ValidChannel (channel))
#else
	if (channel < 0 || channel > 7)
#endif
		Host_Error ("%s: channel = %i", __thisfunc__, channel);

	SV_StopSound (entity, channel);
}

/*
=================
PF_UpdateSoundPos
sends cur pos to client to update this ent/chan pair
=================
*/
static void PF_UpdateSoundPos(void)
{
	int		channel;
	edict_t		*entity;

	entity = G_EDICT(OFS_PARM0);
	channel = G_FLOAT(OFS_PARM1);

#ifdef PR_EXEC_LIVE
	if (!VM_ValidChannel (channel))
#else
	if (channel < 0 || channel > 7)
#endif
		Host_Error ("%s: channel = %i", __thisfunc__, channel);

	SV_UpdateSoundPos (entity, channel);
}

/*
=================
PF_sound

Each entity can have eight independant sound sources, like voice,
weapon, feet, etc.

Channel 0 is an auto-allocate channel, the others override anything
already running on that entity/channel pair.

An attenuation of 0 will play full volume everywhere in the level.
Larger attenuations will drop off.

=================
*/
static void PF_sound (void)
{
	const char	*sample;
	int		channel;
	edict_t		*entity;
	int		volume;
	float	attenuation;

	entity = G_EDICT(OFS_PARM0);
	channel = G_FLOAT(OFS_PARM1);
	sample = PR_SoundToPlay (G_STRING(OFS_PARM2));
#ifdef PR_EXEC_LIVE
	volume = VM_SoundVolume (G_FLOAT(OFS_PARM3));
#else
	volume = G_FLOAT(OFS_PARM3) * 255;
#endif
	attenuation = G_FLOAT(OFS_PARM4);

#ifndef H2W
	if (sv_enttrace_on)
	{
		SV_EntTraceStartSound (entity, channel, sample, volume, attenuation);
		return;
	}
#endif
	SV_StartSound (entity, channel, sample, volume, attenuation);
}

/*
=================
PF_break

break()
=================
*/
static void PF_break (void)
{
	static qboolean done = false;

	if (!done)
	{
		done = true;

		Con_Printf ("break statement\n");
#if defined(PLATFORM_WINDOWS)
		DebugBreak();
#elif defined(PLATFORM_UNIX)
		kill(getpid(), SIGKILL);
#else
		*(int *)-4 = 0;	// dump to debugger
#endif
	}
//	PR_RunError ("break statement");
}

static void PR_SetTrace (trace_t *trace)
{
	*sv_globals.trace_allsolid = trace->allsolid;
	*sv_globals.trace_startsolid = trace->startsolid;
	*sv_globals.trace_fraction = trace->fraction;
	*sv_globals.trace_inwater = trace->inwater;
	*sv_globals.trace_inopen = trace->inopen;
	VectorCopy (trace->endpos, *sv_globals.trace_endpos);
	VectorCopy (trace->plane.normal, *sv_globals.trace_plane_normal);
	*sv_globals.trace_plane_dist =  trace->plane.dist;
	if (trace->ent)
		*sv_globals.trace_ent = EDICT_TO_PROG(trace->ent);
	else
		*sv_globals.trace_ent = EDICT_TO_PROG(sv.edicts);
}

/*
=================
PF_traceline

Used for use tracing and shot targeting
Traces are blocked by bbox and exact bsp entityes, and also slide box entities
if the tryents flag is set.

traceline (vector1, vector2, tryents)
=================
*/
#ifdef PR_EXEC_LIVE
struct vm_trace_args {
	float *mins, *maxs;
	int mode, ignore;
};
extern struct vm_trace_args VM_TraceArgs (float *, float *, int);

static void PF_TraceMove (int area)
{
	struct vm_trace_args args = VM_TraceArgs (G_VECTOR(OFS_PARM0), vec3_origin, area);
	edict_t *ent = PROG_TO_EDICT(args.ignore);
	float save_hull = ent->v.hull;
	trace_t trace;

	ent->v.hull = 0;
	trace = SV_Move (G_VECTOR(OFS_PARM0), args.mins, args.maxs,
			 G_VECTOR(OFS_PARM1), args.mode, ent);
	ent->v.hull = save_hull;
	PR_SetTrace (&trace);
}
#endif

static void PF_traceline (void)
{
#ifdef PR_EXEC_LIVE
	PF_TraceMove (false);
#else
	float	*v1, *v2;
	trace_t	trace;
	int	nomonsters;
	edict_t	*ent;
	float	save_hull;

	v1 = G_VECTOR(OFS_PARM0);
	v2 = G_VECTOR(OFS_PARM1);
	nomonsters = G_FLOAT(OFS_PARM2);
	ent = G_EDICT(OFS_PARM3);

	save_hull = ent->v.hull;
	ent->v.hull = 0;
	trace = SV_Move (v1, vec3_origin, vec3_origin, v2, nomonsters, ent);
	ent->v.hull = save_hull;

	PR_SetTrace (&trace);
#endif
}

#ifdef QUAKE2
extern trace_t SV_Trace_Toss (edict_t *ent, edict_t *ignore);

static void PF_TraceToss (void)
{
	trace_t	trace;
	edict_t	*ent;
	edict_t	*ignore;

	ent = G_EDICT(OFS_PARM0);
	ignore = G_EDICT(OFS_PARM1);

	trace = SV_Trace_Toss (ent, ignore);

	PR_SetTrace (&trace);
}
#endif	/* QUAKE2 */

/*
=================
PF_tracearea

Used for use tracing and shot targeting
Traces are blocked by bbox and exact bsp entityes, and also slide box entities
if the tryents flag is set.

tracearea (vector1, vector2, mins, maxs, tryents)
=================
*/
static void PF_tracearea (void)
{
#ifdef PR_EXEC_LIVE
	PF_TraceMove (true);
#else
	float	*v1, *v2, *mins, *maxs;
	trace_t	trace;
	int	nomonsters;
	edict_t	*ent;
	float	save_hull;

	v1 = G_VECTOR(OFS_PARM0);
	v2 = G_VECTOR(OFS_PARM1);
	mins = G_VECTOR(OFS_PARM2);
	maxs = G_VECTOR(OFS_PARM3);
	nomonsters = G_FLOAT(OFS_PARM4);
	ent = G_EDICT(OFS_PARM5);

	save_hull = ent->v.hull;
	ent->v.hull = 0;
	trace = SV_Move (v1, mins, maxs, v2, nomonsters, ent);
	ent->v.hull = save_hull;

	PR_SetTrace (&trace);
#endif
}

#if 0	/* not used */

struct PointInfo_t
{
	char	Found, NumFound, MarkedWhen;
	struct PointInfo_t	*FromPos, *Next;
};

#define MAX_POINT_X	21
#define MAX_POINT_Y	21
#define MAX_POINT_Z	11
#define MAX_POINT	(MAX_POINT_X * MAX_POINT_Y * MAX_POINT_Z)

struct PointInfo_t PI[MAX_POINT];

extern particle_t	*active_particles, *free_particles;


static int ZOffset, YOffset;

#define POINT_POS(x,y,z)	((z*ZOffset)+(y*YOffset)+(x))

#define POINT_X_SIZE	160
#define POINT_Y_SIZE	160
#define POINT_Z_SIZE	50

#define POINT_MAX_DEPTH	5

static void AddParticle (float *Org, float color)
{
	particle_t	*p;

	p = free_particles;
	free_particles = p->next;
	p->next = active_particles;
	active_particles = p;

	p->die = 99999;
	p->color = color;
	p->type = pt_static;
	VectorClear (p->vel);
	VectorCopy (Org, p->org);
}

static void FindPath (float *StartV, float *EndV, float *Mins, float *Maxs, int NoMonsters, edict_t *Ent)
{
	vec3_t	NewStartV, NewEndV;
	int	XSize, YSize, ZSize;
	int	x, y, z, c, c2, xs, ys, zs, nx, ny, nz, XPos, YPos, ZPos;
	int	StartX, StartY, StartZ, DiffX, DiffY, DiffZ, Diff, OrigDiff;
	int	NumTraces, NumTracesEach, NumMarks;
	float	TracePercent, PercentEach;
	struct PointInfo_t *Pos,*EndPos;//,*ToDo[POINT_MAX_DEPTH];
	int	test;
	trace_t	trace;

	XSize = 11;
	YSize = 11;
	ZSize = 11;

	NumTraces = 0;
	NumMarks = 0;
	ZOffset = XSize*YSize;
	YOffset = XSize;

//	for (c = 0; c < POINT_MAX_DEPTH; c++)
//		ToDo[c] = NULL;

	for (c = 0, Pos = PI; c < MAX_POINT; c++, Pos++)
	{
		Pos->Found = Pos->NumFound = Pos->MarkedWhen = 0;
		Pos->FromPos = Pos->Next = NULL;
	}

	StartX = (XSize) / 2;
	StartY = (YSize) / 2;
	StartZ = (ZSize) / 2;

//	ToDo[0] = &PI[POINT_POS(StartX,StartY,StartZ)];
//	ToDo[0]->Found = 1;

	PI[POINT_POS(StartX,StartY,StartZ)].Found = 1;

	test = 0;
	for (c = 1; c <= 5; c++)
	{
		NumMarks = NumTracesEach = 0;

		for (z = 0, Pos = PI; z < ZSize; z++)
		{
		    for (y = 0; y < YSize; y++)
		    {
			for (x = 0; x < XSize; x++, Pos++)
			{
			    if (Pos->Found == c) {
				for (zs = -1; zs <= 1; zs++)
				{
				    switch (zs) {
				    case -1:
					ZPos = 0;
					if (z == ZPos)
						continue;
					break;
				    case 0:
					ZPos = z;
					break;
				    case 1:
					ZPos = ZSize-1;
					if (z == ZPos)
						continue;
					break;
				    }

				    for (ys = -1; ys <= 1; ys++)
				    {
					switch (ys) {
					case -1:
						YPos = 0;
						if (y == YPos)
							continue;
						break;
					case 0:
						YPos = y;
						break;
					case 1:
						YPos = YSize-1;
						if (y == YPos)
							continue;
						break;
					}

					for (xs = -1; xs <= 1; xs++)
					{
					    if (zs || ys || xs) {
						switch (xs) {
						case -1:
							XPos = 0;
							if (x == XPos)
								continue;
							break;
						case 0:
							XPos = x;
							break;
						case 1:
							XPos = XSize-1;
							if (x == XPos)
								continue;
							break;
						}

						if (XPos == x && YPos == y && ZPos == z)
							continue;

						test++;
						DiffX = abs(x - XPos);
						DiffY = abs(y - YPos);
						DiffZ = abs(z - ZPos);

						Diff = 999;
						if (DiffX && DiffX < Diff)
							Diff = DiffX;
						if (DiffY && DiffY < Diff)
							Diff = DiffY;
						if (DiffZ && DiffZ < Diff)
							Diff = DiffZ;
						if (Diff == 999)
							continue;

						OrigDiff = Diff;

						nx = x;
						ny = y;
						nz = z;
						Diff = 0;

						do {
							Diff++;
							nx += xs;
							ny += ys;
							nz += zs;

							EndPos = &PI[POINT_POS(nx,ny,nz)];

						//	if (EndPos < PI || EndPos >= &PI[MAX_POINT]) {
						//		Diff = 0;
						//		Con_Printf("ERROR2\n");
						//		break;
						//	}
						} while (!EndPos->Found && Diff != OrigDiff);

						if (Diff != OrigDiff || EndPos->Found) {
							nx -= xs;
							ny -= ys;
							nz -= zs;
							Diff--;
						}

						if (!Diff) {
							continue;
						}

						DiffX = x - StartX;
						DiffY = y - StartY;
						DiffZ = z - StartZ;

						NewStartV[0] = StartV[0] + (DiffX * POINT_X_SIZE);
						NewStartV[1] = StartV[1] + (DiffY * POINT_Y_SIZE);
						NewStartV[2] = StartV[2] + (DiffZ * POINT_Z_SIZE);

						DiffX = nx - x;
						DiffY = ny - y;
						DiffZ = nz - z;

						NewEndV[0] = NewStartV[0] + (DiffX * POINT_X_SIZE);
						NewEndV[1] = NewStartV[1] + (DiffY * POINT_Y_SIZE);
						NewEndV[2] = NewStartV[2] + (DiffZ * POINT_Z_SIZE);

						NumTraces++;
						NumTracesEach++;
						trace = SV_Move (NewStartV, Mins, Maxs, NewEndV, NoMonsters, Ent);
					//	trace = SV_Move (NewStartV,vec3_origin, vec3_origin, NewEndV, NoMonsters, Ent);

						TracePercent = trace.fraction;
						PercentEach = 1 / (float)Diff;

					//	OrigStartV[0] = NewStartV[0];
					//	OrigStartV[1] = NewStartV[1];
					//	OrigStartV[2] = NewStartV[2];

						nz = z;
						ny = y;
						nx = x;
						c2 = Pos->Found;

						while (TracePercent >= PercentEach)
						{
							nz += zs;
							ny += ys;
							nx += xs;

						//	NewStartV[0] += xs*POINT_X_SIZE;
						//	NewStartV[1] += ys*POINT_Y_SIZE;
						//	NewStartV[2] += zs*POINT_Z_SIZE;
						//	AddParticle(NewStartV,(test == 2062 ? 255 : 252));

							c2++;

							EndPos = &PI[POINT_POS(nx,ny,nz)];

						//	if (EndPos < PI || EndPos >= &PI[MAX_POINT])
						//	{
						//		Con_Printf("ERROR %d %d\n",OrigDiff,test);
						//		break;
						//	}

							if (EndPos->Found && EndPos->Found <= c2+1)
								break;

							EndPos->Found = c2;
							EndPos->MarkedWhen = Pos->Found;
							EndPos->FromPos = Pos;
							NumMarks++;

							TracePercent -= PercentEach;
						}
					    }
					}
				    }
				}
			    }
			}
		    }
		}

//		Con_Printf("NumMarks: %d  NumTraces: %d\n",NumMarks,NumTracesEach);

		if (!NumMarks)
			break;
	}

//	Con_Printf("\n\n%d traces\n",NumTraces);
}

static void PF_FindPath(void)
{
	float	*v1, *v2, *mins, *maxs;
	int	nomonsters;
	edict_t	*ent;
	double b;

	v1 = G_VECTOR(OFS_PARM0);
	v2 = G_VECTOR(OFS_PARM1);
	mins = G_VECTOR(OFS_PARM2);
	maxs = G_VECTOR(OFS_PARM3);
	nomonsters = G_FLOAT(OFS_PARM4);
	ent = G_EDICT(OFS_PARM5);

	b = Sys_DoubleTime ();
	FindPath(v1, v2, mins, maxs, nomonsters,ent);
	Con_Printf("Time is %10.4f\n", Sys_DoubleTime() - b);
}

/*
=================
PF_checkpos

Returns true if the given entity can move to the given position from it's
current position by walking or rolling.
FIXME: make work...
scalar checkpos (entity, vector)
=================
*/
static void PF_checkpos (void)
{
}
#endif	/* not used */

//============================================================================

/* A whole vis row: Mod_LeafPVS hands out (MAX_MAP_LEAFS+7)/8 bytes at most,
 * and a map with more leafs than that has the rest of its row clamped away
 * there, so it is clamped here too rather than copied off the end. */
static byte	checkpvs[(MAX_MAP_LEAFS+7)/8];

#ifdef PR_EXEC_LIVE
struct vm_client_fields {
	size_t free, health, flags;
	int notarget;
};
struct vm_client_check { int index, refresh, alive; };
extern struct vm_client_check VM_CheckClient (const struct vm_client_fields *,
		const edict_t *, int, int, int, int, double, double);
extern void VM_CachePVS (byte *, size_t, const byte *, int);
extern int VM_CheckVisible (const byte *, int, int);

static void PF_checkclient (void)
{
	static const struct vm_client_fields fields = {
		offsetof(edict_t, free), offsetof(edict_t, v.health),
		offsetof(edict_t, v.flags), FL_NOTARGET
	};
	struct vm_client_check check = VM_CheckClient (&fields, sv.edicts, pr_edict_size,
			sv_max_edicts, SV_MAXCLIENTS, sv.lastcheck,
			sv.time - sv.lastchecktime, SV_CHECKCLTIME);
	edict_t *ent = EDICT_NUM(check.index);
	edict_t *self;
	mleaf_t *leaf;
	vec3_t view;

	/* Both model lookups can report host errors. Publish the new check
	 * only after the row has been obtained, even for a dead fallback. */
	if (check.refresh)
	{
		VectorAdd (ent->v.origin, ent->v.view_ofs, view);
		leaf = Mod_PointInLeaf (view, sv.worldmodel);
		VM_CachePVS (checkpvs, sizeof(checkpvs), Mod_LeafPVS (leaf, sv.worldmodel),
			     sv.worldmodel->numleafs);
		sv.lastcheck = check.index;
		sv.lastchecktime = sv.time;
	}
	if (!check.alive)
	{
		RETURN_EDICT(sv.edicts);
		return;
	}
	self = PROG_TO_EDICT(*sv_globals.self);
	VectorAdd (self->v.origin, self->v.view_ofs, view);
	leaf = Mod_PointInLeaf (view, sv.worldmodel);
	if (!VM_CheckVisible (checkpvs, leaf - sv.worldmodel->leafs, MAX_MAP_LEAFS))
		ent = sv.edicts;
	RETURN_EDICT(ent);
}
#else
static int PF_newcheckclient (int check)
{
	int		i;
	byte	*pvs;
	edict_t	*ent;
	mleaf_t	*leaf;
	vec3_t	org;

// cycle to the next one

	if (check < 1)
		check = 1;
	if (check > SV_MAXCLIENTS)
		check = SV_MAXCLIENTS;

	if (check == SV_MAXCLIENTS)
		i = 1;
	else
		i = check + 1;

	for ( ;  ; i++)
	{
		if (i == SV_MAXCLIENTS+1)
			i = 1;

		ent = EDICT_NUM(i);

		if (i == check)
			break;	// didn't find anything else

		if (ent->free)
			continue;
		if (ent->v.health <= 0)
			continue;
		if ((int)ent->v.flags & FL_NOTARGET)
			continue;

	// anything that is a client, or has a client as an enemy
		break;
	}

// get the PVS for the entity
	VectorAdd (ent->v.origin, ent->v.view_ofs, org);
	leaf = Mod_PointInLeaf (org, sv.worldmodel);
	pvs = Mod_LeafPVS (leaf, sv.worldmodel);
	memcpy (checkpvs, pvs, q_min ((size_t) (sv.worldmodel->numleafs+7)>>3, sizeof(checkpvs)));

	return i;
}

/*
=================
PF_checkclient

Returns a client (or object that has a client enemy) that would be a
valid target.

If there are more than one valid options, they are cycled each frame

If (self.origin + self.viewofs) is not in the PVS of the current target,
it is not returned at all.

name checkclient ()
=================
*/
#define	MAX_CHECK	16
static int c_invis, c_notvis;
static void PF_checkclient (void)
{
	edict_t	*ent, *self;
	mleaf_t	*leaf;
	int		l;
	vec3_t	view;

// find a new check if on a new frame
	if (sv.time - sv.lastchecktime >= SV_CHECKCLTIME)
	{
		sv.lastcheck = PF_newcheckclient (sv.lastcheck);
		sv.lastchecktime = sv.time;
	}

// return check if it might be visible
	ent = EDICT_NUM(sv.lastcheck);
	if (ent->free || ent->v.health <= 0)
	{
		RETURN_EDICT(sv.edicts);
		return;
	}

// if current entity can't possibly see the check entity, return 0
	self = PROG_TO_EDICT(*sv_globals.self);
	VectorAdd (self->v.origin, self->v.view_ofs, view);
	leaf = Mod_PointInLeaf (view, sv.worldmodel);
	l = (leaf - sv.worldmodel->leafs) - 1;
	if ( (l < 0) || l >= MAX_MAP_LEAFS || !(checkpvs[l>>3] & (1 << (l & 7))) )
	{
		c_notvis++;
		RETURN_EDICT(sv.edicts);
		return;
	}

// might be able to see it
	c_invis++;
	RETURN_EDICT(ent);
}
#endif

//============================================================================


/*
=================
PF_stuffcmd

Sends text over to the client's execution buffer

stuffcmd (clientent, value)
=================
*/
#ifdef PR_EXEC_LIVE
struct vm_command { int slot, text; };
extern struct vm_command VM_Command (const int *, int, int, int);

static void PF_Command (int local)
{
	struct vm_command cmd = VM_Command (&G_INT(OFS_PARM0), local,
			local ? 0 : G_EDICTNUM(OFS_PARM0), SV_MAXCLIENTS);
	const char *str;
	client_t *old;

	if (cmd.slot == -2)
		PR_RunError ("Parm 0 not a client");
	str = PR_GetString (cmd.text);
	if (cmd.slot == -1)
	{
		Cbuf_AddText (str);
		return;
	}
	old = host_client;
	host_client = &svs.clients[cmd.slot];
#ifndef H2W
	Host_ClientCommands ("%s", str);
#else
	MSG_WriteByte (&SV_NETMSG(host_client), svc_stufftext);
	MSG_WriteString (&SV_NETMSG(host_client), str);
#endif
	host_client = old;
}

static void PF_stuffcmd (void) { PF_Command (false); }
static void PF_localcmd (void) { PF_Command (true); }
#else
static void PF_stuffcmd (void)
{
	int		entnum;
	const char	*str;
	client_t	*old;

	entnum = G_EDICTNUM(OFS_PARM0);
	if (entnum < 1 || entnum > SV_MAXCLIENTS)
		PR_RunError ("Parm 0 not a client");
	str = G_STRING(OFS_PARM1);

	old = host_client;
	host_client = &svs.clients[entnum-1];
	#ifndef H2W
	Host_ClientCommands ("%s", str);
	#else
	MSG_WriteByte (&SV_NETMSG(host_client), svc_stufftext);
	MSG_WriteString (&SV_NETMSG(host_client), str);
	#endif
	host_client = old;
}

/*
=================
PF_localcmd

Sends text over to the client's execution buffer

localcmd (string)
=================
*/
static void PF_localcmd (void)
{
	const char	*str;

	str = G_STRING(OFS_PARM0);
	Cbuf_AddText (str);
}
#endif

/*
=================
PF_cvar

float cvar (string)

On the Hexen II server, cvar("sv_protocol") is PR_JSHEXEN2_PROTOCOL
(GitHub #731, decided 2026-12-12).  jsHexen2's progs (LevelUpText in
stats.hc, gamecode/hc/{h2,portals} and the sv_gamecode 3 variant) send
their level-up message only when cvar("sv_protocol") == 2026, which is
jsHexen2's way of asking "does the client have centerprint and logprint".
Ours does since #748, but sv_protocol is a console command here, not a
cvar, so Cvar_VariableValue read 0 and the gate never opened.  A real
cvar of that name cannot be registered beside the command
(Cvar_RegisterVariable refuses a name Cmd_Exists knows), so the answer
lives here, for this one name, and nothing else changes: the command,
the sv_protocol global and the wire protocol are untouched.

PlayerAdvanceLevel asks with self set to the recipient. Older clients
send bare prespawn and cannot run these commands. Give just that player
the original Raven messages, even on a server with a mixture of clients.

HexenWorld (hwsv) is left out: its progs never ask, and our client's
HexenWorld path (cl_hw.c) runs only the signon stufftext, so a
centerprint or logprint from hwsv would never reach the console.
=================
*/
#if !defined(H2W)
#define	PR_JSHEXEN2_PROTOCOL	2026
#endif

static void PF_cvar (void)
{
	const char	*str;

	str = G_STRING(OFS_PARM0);

#if !defined(H2W)
	/* Quake's gamecode asks about Quake's data (start.bsp's episode
	 * gates, the sell screen, the episode-end text), never Hexen II's
	 * registered cvar.  #997, #1192 */
#ifdef PR_EXEC_LIVE
	str = VM_CvarName (str, PR_InQuakeCode ());
	if (!str)
#else
	if (PR_InQuakeCode () && !strcmp (str, "registered"))
#endif
	{
		G_FLOAT(OFS_RETURN) = FS_QuakeRegistered ();
		return;
	}
	if (!strcmp (str, "sv_protocol"))
	{
		int player = NUM_FOR_EDICT (PROG_TO_EDICT (*sv_globals.self));
#ifdef PR_EXEC_LIVE
		int index = VM_ClientIndex (player, SV_MAXCLIENTS);
		G_FLOAT(OFS_RETURN) = VM_Protocol (index, index >= 0 && svs.clients[index].printcmds, PR_JSHEXEN2_PROTOCOL);
		return;
#else

		if (player >= 1 && player <= SV_MAXCLIENTS && !svs.clients[player - 1].printcmds)
		{
			G_FLOAT(OFS_RETURN) = 0;
			return;
		}
		G_FLOAT(OFS_RETURN) = PR_JSHEXEN2_PROTOCOL;
		return;
#endif
	}
#ifndef PR_EXEC_LIVE
	/* Game code probes these before requesting extended pursuit or flight.
	 * Both follow the host's switch; neither is a writable cvar. */
	if (!strcmp (str, "pr_monstermovement") || !strcmp (str, "pr_flymovement"))
		str = "jsp_monstermovement";
#endif
#endif

	G_FLOAT(OFS_RETURN) = Cvar_VariableValue (str);
}

/*
=================
PF_cvar_set

float cvar (string)
=================
*/
static void PF_cvar_set (void)
{
	const char	*var, *val;

	var = G_STRING(OFS_PARM0);
	val = G_STRING(OFS_PARM1);

	Cvar_Set (var, val);
}

/*
=================
PF_findradius

Returns a chain of entities that have origins within a spherical area

findradius (origin, radius)
=================
*/
static void PF_findradius (void)
{
#ifdef PR_EXEC_LIVE
	struct vm_builtin_edicts edicts = PR_BuiltinEdicts ();
	G_INT(OFS_RETURN) = VM_FindRadius (&edicts, G_VECTOR(OFS_PARM0), G_FLOAT(OFS_PARM1), SOLID_NOT);
#else
	edict_t	*ent, *chain;
	float	rad;
	float	*org;
	int		i;

	chain = (edict_t *)sv.edicts;

	org = G_VECTOR(OFS_PARM0);
	rad = G_FLOAT(OFS_PARM1);
	rad *= rad;

	ent = NEXT_EDICT(sv.edicts);
	for (i = 1; i < sv.num_edicts; i++, ent = NEXT_EDICT(ent))
	{
		float d, lensq;
		if (ent->free)
			continue;
		if (ent->v.solid == SOLID_NOT)
			continue;

		d = org[0] - (ent->v.origin[0] + (ent->v.mins[0] + ent->v.maxs[0]) * 0.5);
		lensq = d * d;
		if (lensq > rad)
			continue;
		d = org[1] - (ent->v.origin[1] + (ent->v.mins[1] + ent->v.maxs[1]) * 0.5);
		lensq += d * d;
		if (lensq > rad)
			continue;
		d = org[2] - (ent->v.origin[2] + (ent->v.mins[2] + ent->v.maxs[2]) * 0.5);
		lensq += d * d;
		if (lensq > rad)
			continue;

		ent->v.chain = EDICT_TO_PROG(chain);
		chain = ent;
	}

	RETURN_EDICT(chain);
#endif
}


/*
=========
PF_dprint
=========
*/
static void PF_dprint (void)
{
	Con_DPrintf ("%s",PF_VarString(0));
}

/* dprintf/dprintv take a QC format string with exactly one value to
 * substitute, spelled %s in the gamecode that uses them.  Handing the string
 * to Con_DPrintf as the format itself lets any further conversion consume
 * varargs that were never passed -- %n included, where libc allows it.
 * Expand the one %s (and %% for a literal percent) by hand and print every
 * other byte as data, which keeps the intended substitution and nothing
 * else. */
static void PF_DPrintFormat (const char *fmt, const char *value)
{
	const char	*p = fmt;
#ifdef PR_EXEC_LIVE
	int used = 0;
	while (*p)
	{
		const char *literal = p;
		int token = VM_PrintToken (&p, &used);
		if (token == 0)
		{
			Con_DPrintf ("%s", literal);
			return;
		}
		if (token == -2)
			Con_DPrintf ("%s", value);
		else if (token == -1)
			Con_DPrintf ("%%");
		else
			Con_DPrintf ("%.*s", token, literal);
	}
#else
	qboolean	substituted = false;

	while (*p)
	{
		const char	*percent = strchr (p, '%');

		if (!percent)
		{
			Con_DPrintf ("%s", p);
			return;
		}
		if (percent > p)
			Con_DPrintf ("%.*s", (int)(percent - p), p);
		if (percent[1] == 's' && !substituted)
		{
			Con_DPrintf ("%s", value);
			substituted = true;
			p = percent + 2;
		}
		else if (percent[1] == '%')
		{
			Con_DPrintf ("%%");
			p = percent + 2;
		}
		else
		{
			Con_DPrintf ("%%");
			p = percent + 1;
		}
	}
#endif
}

static void PF_dprintf (void)
{
	char temp[256];
	float	v;

	v = G_FLOAT(OFS_PARM1);

#ifdef PR_EXEC_LIVE
	VM_FormatFloat (temp, v);
#else
	if (v == (int)v)
		sprintf (temp, "%d",(int)v);
	else
		sprintf (temp, "%5.1f",v);
#endif

	PF_DPrintFormat (G_STRING(OFS_PARM0), temp);
}

static void PF_dprintv (void)
{
	char temp[256];

#ifdef PR_EXEC_LIVE
	VM_FormatVector (temp, G_VECTOR(OFS_PARM1));
#else
	sprintf (temp, "'%5.1f %5.1f %5.1f'", G_VECTOR(OFS_PARM1)[0], G_VECTOR(OFS_PARM1)[1], G_VECTOR(OFS_PARM1)[2]);
#endif

	PF_DPrintFormat (G_STRING(OFS_PARM0), temp);
}

static void PF_ftos (void)
{
	float	v;
	char	*s;

	v = G_FLOAT(OFS_PARM0);
	s = PR_GetTempString();
#ifdef PR_EXEC_LIVE
	VM_FormatFloat (s, v);
#else
	if (v == (int)v)
		sprintf (s, "%d",(int)v);
	else
		sprintf (s, "%5.1f",v);
#endif
	G_INT(OFS_RETURN) = PR_SetEngineString(s);
}

static void PR_FabsWords (float *words)
{
#ifdef PR_EXEC_LIVE
	words[OFS_RETURN] = VM_Fabs (words[OFS_PARM0]);
#else
	words[OFS_RETURN] = fabs(words[OFS_PARM0]);
#endif
}

static void PF_fabs (void)
{
	PR_FabsWords (pr_globals);
}

static void PF_vtos (void)
{
	char	*s;

	s = PR_GetTempString();
#ifdef PR_EXEC_LIVE
	VM_FormatVector (s, G_VECTOR(OFS_PARM0));
#else
	sprintf (s, "'%5.1f %5.1f %5.1f'", G_VECTOR(OFS_PARM0)[0], G_VECTOR(OFS_PARM0)[1], G_VECTOR(OFS_PARM0)[2]);
#endif
	G_INT(OFS_RETURN) = PR_SetEngineString(s);
}

#ifdef QUAKE2
static void PF_etos (void)
{
	char	*s;

	s = PR_GetTempString();
	sprintf (s, "entity %i", G_EDICTNUM(OFS_PARM0));
	G_INT(OFS_RETURN) = PR_SetEngineString(s);
}
#endif

static void PF_Spawn (void)
{
	edict_t	*ed;

	ed = ED_Alloc();

	RETURN_EDICT(ed);
}

static void PF_SpawnTemp (void)
{
	edict_t	*ed;

	ed = ED_Alloc_Temp();

	RETURN_EDICT(ed);
}

static void PF_Remove (void)
{
	edict_t	*ed;
	int i;

	ed = G_EDICT(OFS_PARM0);
	if (ed == sv.edicts)
	{
		Con_DPrintf("Tried to remove the world at %s in %s!\n",
				PR_GetString(pr_xfunction->s_name), PR_GetString(pr_xfunction->s_file));
		return;
	}

	i = NUM_FOR_EDICT(ed);
	if (i <= SV_MAXCLIENTS)
	{
		Con_DPrintf("Tried to remove a client at %s in %s!\n",
				PR_GetString(pr_xfunction->s_name), PR_GetString(pr_xfunction->s_file));
		return;
	}
	ED_Free (ed);
}


// entity (entity start, .string field, string match) find = #5;
static void PF_Find (void)
#if defined(PR_EXEC_LIVE) && !defined(QUAKE2)
{
	struct vm_builtin_edicts edicts = PR_BuiltinEdicts ();
	int start = G_EDICTNUM(OFS_PARM0);
	int bad, result = VM_FindEntity (&edicts, start, G_INT(OFS_PARM1), G_STRING(OFS_PARM2), &bad);
	if (result < 0)
	{
		PR_GetString (bad);	/* Original host error, outside Rust. */
		return;
	}
	G_INT(OFS_RETURN) = result;
}
#elif defined(QUAKE2)
{
	int		e;
	int		f;
	const char	*s, *t;
	edict_t	*ed;
	edict_t	*first;
	edict_t	*second;
	edict_t	*last;

	first = second = last = (edict_t *)sv.edicts;
	e = G_EDICTNUM(OFS_PARM0);
	f = G_INT(OFS_PARM1);
	s = G_STRING(OFS_PARM2);
	if (!s)
		PR_RunError ("%s: bad search string", __thisfunc__);

	for (e++ ; e < sv.num_edicts ; e++)
	{
		ed = EDICT_NUM(e);
		if (ed->free)
			continue;
		t = E_STRING(ed,f);
		if (!t)
			continue;
		if (!strcmp(t,s))
		{
			if (first == (edict_t *)sv.edicts)
				first = ed;
			else if (second == (edict_t *)sv.edicts)
				second = ed;
			ed->v.chain = EDICT_TO_PROG(last);
			last = ed;
		}
	}

	if (first != last)
	{
		if (last != second)
			first->v.chain = last->v.chain;
		else
			first->v.chain = EDICT_TO_PROG(last);
		last->v.chain = EDICT_TO_PROG((edict_t *)sv.edicts);
		if (second && second != last)
			second->v.chain = EDICT_TO_PROG(last);
	}
	RETURN_EDICT(first);
}
#else
{
	int		e;
	int		f;
	const char	*s, *t;
	edict_t	*ed;

	e = G_EDICTNUM(OFS_PARM0);
	f = G_INT(OFS_PARM1);
	s = G_STRING(OFS_PARM2);
	if (!s)
		PR_RunError ("%s: bad search string", __thisfunc__);

	for (e++ ; e < sv.num_edicts ; e++)
	{
		ed = EDICT_NUM(e);
		if (ed->free)
			continue;
		t = E_STRING(ed,f);
		if (!t)
			continue;
		if (!strcmp(t,s))
		{
			RETURN_EDICT(ed);
			return;
		}
	}

	RETURN_EDICT(sv.edicts);
}
#endif	/* QUAKE2 */

#if 0
static void PF_FindFloat (void)
{
	int		e;
	int		f;
	float	s, t;
	edict_t	*ed;

	e = G_EDICTNUM(OFS_PARM0);
	f = G_INT(OFS_PARM1);
	s = G_FLOAT(OFS_PARM2);
	if (!s)
		PR_RunError ("%s: bad search string", __thisfunc__);

	for (e++ ; e < sv.num_edicts ; e++)
	{
		ed = EDICT_NUM(e);
		if (ed->free)
			continue;
		t = E_FLOAT(ed,f);
		if (t == s)
		{
			RETURN_EDICT(ed);
			return;
		}
	}

	RETURN_EDICT(sv.edicts);
}
#endif	/* #if 0 */

static void PR_CheckEmptyString (const char *s)
{
	if (s[0] <= ' ')
		PR_RunError ("Bad string");
}

static void PF_precache_file (void)
{	// precache_file is only used to copy files with qcc, it does nothing
	G_INT(OFS_RETURN) = G_INT(OFS_PARM0);
}

#ifdef PR_EXEC_LIVE
/* Success names a vacant slot. A duplicate or omitted campaign sound
 * returns -1 without touching the table. */
static int PR_PrecacheIndex (const char *caller, const char *const *table, int limit,
			     const char *name, qboolean campaign)
{
	int i = VM_PrecacheSlot (table, limit, name, sv.state == ss_loading, ignore_precache, campaign);
	switch (i)
	{
	case -1: PR_RunError ("%s: Precache can only be done in spawn functions", caller);
	case -2: PR_RunError ("Bad string");
	case -3: PR_RunError ("%s: overflow", caller);
#ifdef H2W
	case -4:
		if (!sv.sound_overflow)
		{
			sv.sound_overflow = true;
			Con_Printf ("Campaign sound limit (%d) reached; additional sounds will be silent\n",
				    MAX_SOUNDS - 1);
		}
		Con_DPrintf ("%s: omitting %s\n", caller, name);
		return -1;
#endif
	case -5: return -1;
	default: return i;
	}
}
#endif

static void PR_PrecacheSound (const char *s)
{
	int		i;
	const int	limit = PR_MaxSounds ();
#ifdef PR_EXEC_LIVE
#ifdef H2W
	const qboolean campaign = !deathmatch.integer;
#else
	const qboolean campaign = false;
#endif
	i = PR_PrecacheIndex (__thisfunc__, sv.sound_precache, limit, s, campaign);
	if (i >= 0)
		sv.sound_precache[i] = s;
#else

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError ("%s: Precache can only be done in spawn functions", __thisfunc__);

	PR_CheckEmptyString (s);

	for (i = 0; i < limit; i++)
	{
		if (!sv.sound_precache[i])
		{
			sv.sound_precache[i] = s;
			return;
		}
		if (!strcmp(sv.sound_precache[i], s))
			return;
	}
#ifdef H2W
	/* Campaign maps can exceed HW's byte-sized sound indices with or
	 * without co-op. Keep assigned indices stable; omit excess sounds. */
	if (!deathmatch.integer)
	{
		if (!sv.sound_overflow)
		{
			sv.sound_overflow = true;
			Con_Printf ("Campaign sound limit (%d) reached; additional sounds will be silent\n",
						MAX_SOUNDS - 1);
		}
		Con_DPrintf ("%s: omitting %s\n", __thisfunc__, s);
		return;
	}
#endif
	PR_RunError ("%s: overflow", __thisfunc__);
#endif
}

#ifndef H2W
/* Quake's side precaches its private name; the copy lives as long as the
 * level's hunk, which is as long as the precache list does. */
static void PR_PrecacheSoundSide (const char *s, qboolean quake_side)
{
	char	quake[MAX_QPATH];

	if (!QuakeSound_Wants (quake_side, FS_QuakeMode () != FS_QUAKE_NONE, s) ||
	    !QuakeSound_Name (quake, sizeof(quake), s))
	{
		PR_PrecacheSound (s);
		return;
	}
	if (!PR_SoundPrecached (quake))
		PR_PrecacheSound (Hunk_Strdup (quake, "qsound"));
}
#define PR_PrecacheSoundFromSide(s)	PR_PrecacheSoundSide (s, PR_InQuakeCode ())
#else
#define PR_PrecacheSoundFromSide(s)	PR_PrecacheSound (s)
#endif

static void PF_precache_sound (void)
{
	PR_PrecacheSoundFromSide (G_STRING(OFS_PARM0));
	G_INT(OFS_RETURN) = G_INT(OFS_PARM0);
}

/* The numbered precache builtins gate assets, not the chosen campaign.
 * Quake bypasses the retail check only for the second pair. */
static qboolean PR_CanPrecache2 (void)
{
#ifdef PR_EXEC_LIVE
	return VM_CanPrecache (2, registered.integer, PF_QuakeProgs (), oem.integer);
#else
	return registered.integer || PF_QuakeProgs ();
#endif
}

static qboolean PR_CanPrecache3 (void)
{
#ifdef PR_EXEC_LIVE
	return VM_CanPrecache (3, registered.integer, false, oem.integer);
#else
	return registered.integer || oem.integer;
#endif
}

static void PF_precache_sound2 (void)
{
	if (!PR_CanPrecache2 ())
		return;

	PF_precache_sound();
}

static void PF_precache_sound3 (void)
{
	if (!PR_CanPrecache3 ())
		return;

	PF_precache_sound();
}

#ifndef H2W
static void PF_precache_sound4 (void)
{//mission pack only
	if (!registered.integer)
		return;

	PF_precache_sound();
}
#endif

static void PR_PrecacheModel (const char *s)
{
	int		i;
#ifdef PR_EXEC_LIVE
	i = PR_PrecacheIndex (__thisfunc__, sv.model_precache, MAX_MODELS, s, false);
	if (i >= 0)
		PF_CacheModel (i, s);
#else

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError ("%s: Precache can only be done in spawn functions", __thisfunc__);

	PR_CheckEmptyString (s);

	for (i = 0; i < MAX_MODELS; i++)
	{
		if (!sv.model_precache[i])
		{
			PF_CacheModel (i, s);
			return;
		}
		if (!strcmp(sv.model_precache[i], s))
			return;	/* duplicate precache */
	}
	PR_RunError ("%s: overflow", __thisfunc__);
#endif
}

static void PF_precache_model (void)
{
	PR_PrecacheModel (G_STRING(OFS_PARM0));
	G_INT(OFS_RETURN) = G_INT(OFS_PARM0);
}

#ifndef H2W
/* Quake normally loads these in worldspawn and W_Precache, neither of
 * which runs when Hexen II owns the world and player weapons.  Quake's
 * monsters and teleporters play the sounds, so they are Quake's files. */
void PR_CrossPrecache (void)
{
	PR_PrecacheModel ("progs/gib1.mdl");
	PR_PrecacheModel ("progs/gib2.mdl");
	PR_PrecacheModel ("progs/gib3.mdl");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "player/udeath.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "weapons/grenade.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "weapons/bounce.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "weapons/r_exp3.wav");
	PR_PrecacheModel ("progs/s_explod.spr");
	/* launch_spike sets this before Wiz_FastFire selects w_spike. */
	PR_PrecacheModel ("progs/spike.mdl");
	/* play_teleport picks one at random for Quake's teleporters. */
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele1.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele2.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele3.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele4.wav");
	PR_PrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele5.wav");
}

/* For sounds the engine assigns after a Hexen II spawn function. */
void PR_CrossPrecacheSound (const char *s)
{
	PR_PrecacheSound (s);
}

void PR_CrossPrecacheModel (const char *s)
{
	PR_PrecacheModel (s);
}
#endif

static void PF_precache_model2 (void)
{
	if (!PR_CanPrecache2 ())
		return;

	PF_precache_model();
}

static void PF_precache_model3 (void)
{
	if (!PR_CanPrecache3 ())
		return;

	PF_precache_model();
}

#ifndef H2W
static void PF_precache_model4 (void)
{
	if (!registered.integer)
		return;
	PF_precache_model();
}
#endif

static void PF_precache_puzzle_model (void)
{
	int		i;
	const char	*s, *temp;

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError ("%s: Precache can only be done in spawn functions", __thisfunc__);

	s = G_STRING(OFS_PARM0);
	G_INT(OFS_RETURN) = G_INT(OFS_PARM0);

	PR_CheckEmptyString (s);
	temp = va ("models/puzzle/%s.mdl", s);

#ifdef PR_EXEC_LIVE
	i = VM_CacheSlot (sv.model_precache, MAX_MODELS, temp);
	if (i == MAX_MODELS)
		PR_RunError ("%s: overflow", __thisfunc__);
	if (!sv.model_precache[i])
		PF_CacheModel (i, Hunk_Strdup (temp, "puzzlemodel"));
#else
	for (i = 0; i < MAX_MODELS; i++)
	{
		if (!sv.model_precache[i])
		{
			s = (const char *)Hunk_Strdup(temp, "puzzlemodel");
			PF_CacheModel (i, s);
			return;
		}
		if (!strcmp(sv.model_precache[i], temp))
			return;
	}
	PR_RunError ("%s: overflow", __thisfunc__);
#endif
}


static void PF_coredump (void)
{
	ED_PrintEdicts ();
}

static void PF_traceon (void)
{
	pr_trace = true;
}

static void PF_traceoff (void)
{
	pr_trace = false;
}

static void PF_eprint (void)
{
	ED_PrintNum (G_EDICTNUM(OFS_PARM0));
}

#include "pr_walkmove.h"

/*
===============
PF_droptofloor

void() droptofloor
===============
*/
static void PF_droptofloor (void)
{
	edict_t		*ent;
	vec3_t		end;
	trace_t		trace;

	ent = PROG_TO_EDICT(*sv_globals.self);

#ifdef PR_EXEC_LIVE
	VM_DropEnd (ent->v.origin, end);
#else
	VectorCopy (ent->v.origin, end);
	end[2] -= 256;
#endif

	trace = SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, end, false, ent);

#ifdef PR_EXEC_LIVE
	if (!VM_Land (trace.fraction, trace.allsolid, trace.endpos, ent->v.origin))
#else
	if (trace.fraction == 1 || trace.allsolid)
#endif
	{
		Con_DPrintf ("droptofloor failed: %s at '%.1f %.1f %.1f' size '%.1f %.1f %.1f'->'%.1f %.1f %.1f' "
			     "(%s, frac %.4f, startsolid %d, allsolid %d, hit '%s')\n",
			     PR_GetString(ent->v.classname),
			     ent->v.origin[0], ent->v.origin[1], ent->v.origin[2],
			     ent->v.mins[0], ent->v.mins[1], ent->v.mins[2],
			     ent->v.maxs[0], ent->v.maxs[1], ent->v.maxs[2],
			     trace.allsolid ? "stuck in solid" : "no floor within 256",
			     trace.fraction, trace.startsolid, trace.allsolid,
			     (trace.ent && trace.ent->v.classname) ? PR_GetString(trace.ent->v.classname) : "none");
		G_FLOAT(OFS_RETURN) = 0;
	}
	else
	{
#ifndef PR_EXEC_LIVE
		VectorCopy (trace.endpos, ent->v.origin);
#endif
		SV_LinkEdict (ent, false);
		ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
		ent->v.groundentity = EDICT_TO_PROG(trace.ent);
		G_FLOAT(OFS_RETURN) = 1;
	}
}

static qboolean PR_ReceivesLightStyle (const client_t *client)
{
#ifdef H2W
	return client->state == cs_spawned;
#else
	return client->active || client->spawned;
#endif
}

static void PR_SendLightStyle (int style, const char *val)
{
	client_t *client;
	int i;

	if (sv.state != ss_active)
		return;
#ifndef H2W
	if (style >= SV_WireLightStyles ())
		return;
#endif
	for (i = 0, client = svs.clients; i < SV_MAXCLIENTS; i++, client++)
	{
		if (!PR_ReceivesLightStyle (client))
			continue;
		MSG_WriteChar (&SV_NETMSG(client), svc_lightstyle);
		MSG_WriteChar (&SV_NETMSG(client), style);
		MSG_WriteString (&SV_NETMSG(client), val);
	}
}

/*
===============
PF_lightstyle

void(float style, string value) lightstyle
===============
*/
static void PF_lightstyle (void)
{
	int		style;
	const char	*val;

	style = G_FLOAT(OFS_PARM0);
	val = G_STRING(OFS_PARM1);

// bounds check to avoid clobbering sv struct
	if (style < 0 || style >= MAX_LIGHTSTYLES)
		Host_Error("%s: style = %d", __thisfunc__, style);

// change the string in sv
	sv.lightstyles[style] = val;
	PR_SendLightStyle (style, val);
}

//==========================================================================
//
// PF_lightstylevalue
//
// float lightstylevalue(float style);
//
//==========================================================================

static void PF_lightstylevalue(void)
{
#ifdef PR_EXEC_LIVE
#ifdef SERVERONLY
	const int scale = 1;
#else
	const int scale = 22;
#endif
	G_FLOAT(OFS_RETURN) = VM_StyleValue (d_lightstylevalue, MAX_LIGHTSTYLES, G_FLOAT(OFS_PARM0), scale);
#else
	int style;

	if (!(G_FLOAT(OFS_PARM0) >= 0 && G_FLOAT(OFS_PARM0) < MAX_LIGHTSTYLES))
	{
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}

	style = G_FLOAT(OFS_PARM0);
#ifdef SERVERONLY
	G_FLOAT(OFS_RETURN) = d_lightstylevalue[style];
#else
	// Only the renderer scales each light level by 22 in R_AnimateLight.
	G_FLOAT(OFS_RETURN) = d_lightstylevalue[style] / 22;
#endif
#endif
}

//==========================================================================
//
// PF_lightstylestatic
//
// void lightstylestatic(float style, float value);
//
//==========================================================================

static const char *styleDefs[] =
{
	"a", "b", "c", "d", "e", "f", "g",
	"h", "i", "j", "k", "l", "m", "n",
	"o", "p", "q", "r", "s", "t", "u",
	"v", "w", "x", "y", "z"
};

static void PF_lightstylestatic(void)
{
	int	value, styleNumber;
	const char	*styleString;

	/* PF_lightstyle bounds-checks its style; this sibling never did, so a
	 * QC-supplied styleNumber wrote a known pointer over whatever follows
	 * sv.lightstyles.  Check the float before casting: an out-of-range or
	 * NaN float-to-int conversion is undefined before any int check runs. */
#ifdef PR_EXEC_LIVE
	styleNumber = VM_StaticStyle (G_FLOAT(OFS_PARM0), MAX_LIGHTSTYLES, G_FLOAT(OFS_PARM1), &value);
	if (styleNumber < 0)
	{
		Con_DPrintf ("%s: style = %g\n", __thisfunc__, G_FLOAT(OFS_PARM0));
		return;
	}
#else
	if (!(G_FLOAT(OFS_PARM0) >= 0 && G_FLOAT(OFS_PARM0) < MAX_LIGHTSTYLES))
	{
		Con_DPrintf ("%s: style = %g\n", __thisfunc__, G_FLOAT(OFS_PARM0));
		return;
	}
	styleNumber = G_FLOAT(OFS_PARM0);
	value = G_FLOAT(OFS_PARM1);
	if (value < 0)
	{
		value = 0;
	}
	else if (value > 'z'-'a')
	{
		value = 'z'-'a';
	}
#endif
	styleString = styleDefs[value];

	// Change the string in sv
	sv.lightstyles[styleNumber] = styleString;
	#ifdef SERVERONLY
	d_lightstylevalue[styleNumber] = value;
	#endif
	PR_SendLightStyle (styleNumber, styleString);
}

/* Hexen II alone uses a tenth rather than rounding to nearest. */
#ifndef PR_EXEC_LIVE
static double PR_RoundBias (void)
{
#ifdef H2W
	return 0.5;
#else
	return PF_QuakeProgs () ? 0.5 : 0.1;
#endif
}
#endif

static void PR_RoundWords (float *words)
{
#ifdef PR_EXEC_LIVE
#ifdef H2W
	words[OFS_RETURN] = VM_Round (words[OFS_PARM0], true);
#else
	words[OFS_RETURN] = VM_Round (words[OFS_PARM0], PF_QuakeProgs ());
#endif
#else
	float f = words[OFS_PARM0];
	double bias = PR_RoundBias ();
	words[OFS_RETURN] = (f > 0) ? (int)(f + bias) : (int)(f - bias);
#endif
}

static void PF_rint (void)
{
	PR_RoundWords (pr_globals);
}

static void PF_floor (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Floor (G_FLOAT(OFS_PARM0));
#else
	G_FLOAT(OFS_RETURN) = floor(G_FLOAT(OFS_PARM0));
#endif
}

static void PF_ceil (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Ceil (G_FLOAT(OFS_PARM0));
#else
	G_FLOAT(OFS_RETURN) = ceil(G_FLOAT(OFS_PARM0));
#endif
}


/*
=============
PF_checkbottom
=============
*/
static void PF_checkbottom (void)
{
	edict_t	*ent;

	ent = G_EDICT(OFS_PARM0);

	G_FLOAT(OFS_RETURN) = SV_CheckBottom (ent);
}

/*
=============
PF_pointcontents
=============
*/
static void PF_pointcontents (void)
{
	float	*v;

	v = G_VECTOR(OFS_PARM0);

	G_FLOAT(OFS_RETURN) = SV_PointContents (v);
}

/*
=============
PF_nextent

entity nextent(entity)
=============
*/
static void PF_nextent (void)
{
#ifdef PR_EXEC_LIVE
	struct vm_builtin_edicts edicts = PR_BuiltinEdicts ();
	G_INT(OFS_RETURN) = VM_FindEntity (&edicts, G_EDICTNUM(OFS_PARM0), 0, NULL, NULL);
#else
	int		i;
	edict_t	*ent;

	i = G_EDICTNUM(OFS_PARM0);
	while (1)
	{
		i++;
		if (i == sv.num_edicts)
		{
			RETURN_EDICT(sv.edicts);
			return;
		}
		ent = EDICT_NUM(i);
		if (!ent->free)
		{
			RETURN_EDICT(ent);
			return;
		}
	}
#endif
}

/*
=============
PF_aim

Pick a vector for the player to shoot along
vector aim(entity, missilespeed)
=============
*/
cvar_t	sv_aim = {"sv_aim", "0.93", CVAR_NONE};
static void PF_aim (void)
{
#ifdef PR_EXEC_LIVE
	struct vm_aim aim;
	struct vm_builtin_edicts edicts;
	edict_t *ent = G_EDICT(OFS_PARM0);
#ifndef H2W
	const int h2targets = progs == pr_qplayer_image;
#else
	const int h2targets = false;
#endif
	trace_t tr;
	VM_StartAim (&aim, &builtin_fields, ent, G_VECTOR(OFS_PARM1), *sv_globals.v_forward,
		     PF_QuakeProgs (), h2targets, DAMAGE_YES);
	do
	{
		float save_hull = ent->v.hull;
		ent->v.hull = 0;
		tr = SV_Move (aim.start, vec3_origin, vec3_origin, aim.end, false, ent);
		ent->v.hull = save_hull;
		edicts = PR_BuiltinEdicts ();
	} while (VM_ResumeAim (&aim, &edicts, tr.ent, teamplay.integer, sv_aim.value,
			       *sv_globals.v_forward, G_VECTOR(OFS_RETURN)));
#else
	edict_t	*ent, *check, *bestent;
	vec3_t	start, dir, end, bestdir;
	int		i, j;
	trace_t	tr;
	float	dist, bestdist;
	const qboolean quake = PF_QuakeProgs ();
#ifndef H2W
	/* -quakeplayer aims at Hexen II monsters, which stand on their
	 * origin; the link already moved Quake's DAMAGE_AIM to DAMAGE_YES. */
	const qboolean h2targets = quake && progs == pr_qplayer_image;
#else
	const qboolean h2targets = false;
#endif
	const int aim_damage = quake && !h2targets ? 2 : DAMAGE_YES;	/* Quake DAMAGE_AIM */
	float	*shot_org;
	float	save_hull;

	ent = G_EDICT(OFS_PARM0);
	/* Quake aim(entity, speed) shoots from the entity. Hexen II inserts
	 * a shot origin before speed. Neither uses the missile speed. */
	shot_org = quake ? ent->v.origin : G_VECTOR(OFS_PARM1);
	VectorCopy (shot_org, start);
	start[2] += 20;

// try sending a trace straight
	VectorCopy (*sv_globals.v_forward, dir);
	VectorMA (start, 2048, dir, end);

	save_hull = ent->v.hull;
	ent->v.hull = 0;
	tr = SV_Move (start, vec3_origin, vec3_origin, end, false, ent);
	ent->v.hull = save_hull;

	if (tr.ent && tr.ent->v.takedamage == aim_damage
		&& (!teamplay.integer || ent->v.team <= 0 || ent->v.team != tr.ent->v.team) )
	{
		VectorCopy (*sv_globals.v_forward, G_VECTOR(OFS_RETURN));
		return;
	}

// try all possible entities
	VectorCopy (dir, bestdir);
	bestdist = sv_aim.value;
	bestent = NULL;

	check = NEXT_EDICT(sv.edicts);
	for (i = 1; i < sv.num_edicts; i++, check = NEXT_EDICT(check) )
	{
		if (check->v.takedamage != aim_damage)
			continue;
		if (check == ent)
			continue;
		if (teamplay.integer && ent->v.team > 0 && ent->v.team == check->v.team)
			continue;	// don't aim at teammate
		for (j = 0; j < 3; j++)
			end[j] = check->v.origin[j] + 0.5 * (check->v.mins[j] + check->v.maxs[j]);
		VectorSubtract (end, start, dir);
		VectorNormalize (dir);
		dist = DotProduct (dir, *sv_globals.v_forward);
		if (dist < bestdist)
			continue;	// to far to turn
		save_hull = ent->v.hull;
		ent->v.hull = 0;
		tr = SV_Move (start, vec3_origin, vec3_origin, end, false, ent);
		ent->v.hull = save_hull;
		if (tr.ent == check)
		{	// can shoot at this one
			bestdist = dist;
			bestent = check;
		}
	}

	if (bestent)
	{
		if (quake && !h2targets)
			VectorSubtract (bestent->v.origin, shot_org, dir);
		else
		{	/* Hexen II origins are at the base; aim at the middle. */
			vec3_t hold_org;
			VectorCopy (bestent->v.origin, hold_org);
			hold_org[2] += 0.5 * bestent->v.maxs[2];
			VectorSubtract (hold_org, shot_org, dir);
		}
		dist = DotProduct (dir, *sv_globals.v_forward);
		VectorScale (*sv_globals.v_forward, dist, end);
		end[2] = dir[2];
		VectorNormalize (end);
		VectorCopy (end, G_VECTOR(OFS_RETURN));
	}
	else
	{
		VectorCopy (bestdir, G_VECTOR(OFS_RETURN));
	}
#endif
}

/*
==============
PF_changeyaw

This was a major timewaster in progs, so it was converted to C
==============
*/
void PF_changeyaw (void)
{
#ifdef PR_EXEC_LIVE
	edict_t *ent = PROG_TO_EDICT(*sv_globals.self);
	G_FLOAT(OFS_RETURN) = VM_Turn (&ent->v.angles[1], ent->v.ideal_yaw, ent->v.yaw_speed);
#else
	edict_t		*ent;
	float		ideal, current, move, speed;

	ent = PROG_TO_EDICT(*sv_globals.self);
	current = anglemod( ent->v.angles[1] );
	ideal = ent->v.ideal_yaw;
	speed = ent->v.yaw_speed;

	if (current == ideal)
	{
		G_FLOAT(OFS_RETURN) = 0;
		return;
	}
	move = ideal - current;

	if (ideal > current)
	{
		if (move >= 180)
			move = move - 360;
	}
	else
	{
		if (move <= -180)
			move = move + 360;
	}

	G_FLOAT(OFS_RETURN) = move;

	if (move > 0)
	{
		if (move > speed)
			move = speed;
	}
	else
	{
		if (move < -speed)
			move = -speed;
	}

	ent->v.angles[1] = anglemod (current + move);
#endif
}

#ifndef H2W
/* The builtins Quake's boss code calls, for the engine that plays it in
 * the Quake maps mode (pr_edict.c, #1275).  They write the parameter
 * globals: a caller inside OP_CALL keeps its own. */
void PR_QuakeSetModel (edict_t *e, const char *m)
{
	G_INT(OFS_PARM0) = EDICT_TO_PROG(e);
	G_INT(OFS_PARM1) = PR_SetEngineString(m);
	PF_setmodel ();
}

void PR_QuakeSetSize (edict_t *e, const vec3_t mins, const vec3_t maxs)
{
	vec3_t	lo, hi;

	VectorCopy (mins, lo);
	VectorCopy (maxs, hi);
	SetMinMaxSize (e, lo, hi, false);
}

float PR_QuakeRandom (void)
{
	return PR_RandomFloat ();
}

void PR_QuakeLightStyle (int style, const char *val)
{
	G_FLOAT(OFS_PARM0) = style;
	G_INT(OFS_PARM1) = PR_SetEngineString(val);
	PF_lightstyle ();
}

/* ChangeYaw, on e */
void PR_QuakeChangeYaw (edict_t *e)
{
	int	oself = *sv_globals.self;

	*sv_globals.self = EDICT_TO_PROG(e);
	PF_changeyaw ();
	*sv_globals.self = oself;
}
#endif

#ifdef QUAKE2
/*
==============
PF_changepitch
==============
*/
static void PF_changepitch (void)
{
#ifdef PR_EXEC_LIVE
	edict_t *ent = G_EDICT(OFS_PARM0);
	VM_Turn (&ent->v.angles[0], ent->v.idealpitch, ent->v.pitch_speed);
#else
	edict_t		*ent;
	float		ideal, current, move, speed;

	ent = G_EDICT(OFS_PARM0);
	current = anglemod( ent->v.angles[0] );
	ideal = ent->v.idealpitch;
	speed = ent->v.pitch_speed;

	if (current == ideal)
		return;
	move = ideal - current;
	if (ideal > current)
	{
		if (move >= 180)
			move = move - 360;
	}
	else
	{
		if (move <= -180)
			move = move + 360;
	}
	if (move > 0)
	{
		if (move > speed)
			move = speed;
	}
	else
	{
		if (move < -speed)
			move = -speed;
	}

	ent->v.angles[0] = anglemod (current + move);
#endif
}
#endif	/* QUAKE2 */

/*
===============================================================================

MESSAGE WRITING

===============================================================================
*/

#ifdef PR_EXEC_LIVE /* network */
/* pr_network.rs selects the action; only C can resolve edicts, reserve
 * signon space or raise a VM error. The MSG_Write* leaves are Rust already. */
struct vm_write_dest {
	sizebuf_t *buffer;
	int action; /* reserve length for a direct buffer; otherwise a host action */
};
extern struct vm_write_dest VM_WriteDest (float, sizebuf_t *, sizebuf_t *, sizebuf_t *, int);
extern void VM_WriteByte (sizebuf_t *, float, int (*)(int), int (*)(void), int);
extern void VM_WriteChar (sizebuf_t *, float);
extern void VM_WriteShort (sizebuf_t *, float);
extern void VM_WriteLong (sizebuf_t *, float);
extern void VM_WriteAngle (sizebuf_t *, float, int);
extern int VM_StaticReserve (int, int *);
extern void VM_WriteStatic (sizebuf_t *, int, float, float, float, float,
			    float, float, const float *, const float *, int);

#ifdef H2W
#define PR_NET_HW 1
#define PR_WIDE_ANGLES 0
#else
#define PR_NET_HW 0
#define PR_WIDE_ANGLES H2_JSProtocol19 (sv_protocol)
static int PR_QuakeTempEntity (void)
{
	return PR_InQuakeCode () && FS_QuakeMode () != FS_QUAKE_NONE;
}
#endif

static sizebuf_t *WriteDest (void)
{
	int client;
	struct vm_write_dest dest = VM_WriteDest (G_FLOAT(OFS_PARM0), &sv.reliable_datagram,
#ifdef H2W
						&sv.signon, &sv.multicast, sv.state == ss_loading);
#else
						&sv.signon, NULL, 0);
	if (dest.buffer && dest.action)
		SV_ReserveSignonSpace (dest.action);
#endif
	if (dest.buffer)
		return dest.buffer;
	switch (dest.action)
	{
	case MSG_BROADCAST:
		return SV_BroadcastDest ();
	case MSG_ONE:
		client = VM_ClientIndex (NUM_FOR_EDICT(PROG_TO_EDICT(*sv_globals.msg_entity)), SV_MAXCLIENTS);
		if (client < 0)
			PR_RunError ("%s: not a client", __thisfunc__);
		return &SV_NETMSG(svs.clients + client);
#ifdef H2W
	case -2:
		PR_RunError ("%s: MSG_INIT can only be written in spawn functions", __thisfunc__);
#endif
	default:
		PR_RunError ("%s: bad destination", __thisfunc__);
	}
}

static void PF_WriteByte (void)
{
	sizebuf_t *buf = WriteDest ();
#ifdef H2W
	VM_WriteByte (buf, G_FLOAT(OFS_PARM1), NULL, NULL, svc_temp_entity);
#else
	VM_WriteByte (buf, G_FLOAT(OFS_PARM1), QuakeTEnt_ToWire, PR_QuakeTempEntity, svc_temp_entity);
#endif
}

static void PF_WriteChar (void)
{
	VM_WriteChar (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteShort (void)
{
	VM_WriteShort (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteLong (void)
{
	VM_WriteLong (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteAngle (void)
{
	VM_WriteAngle (WriteDest(), G_FLOAT(OFS_PARM1), PR_WIDE_ANGLES);
}
#else
static sizebuf_t *WriteDest (void)
{
	int		entnum;
	int		dest;
	edict_t	*ent;

	dest = G_FLOAT(OFS_PARM0);
	switch (dest)
	{
	case MSG_BROADCAST:
		/* sv.datagram has allowoverflow false, so the first QC write past the
		 * end is Sys_Error straight to desktop.  The engine's own datagram
		 * writers all test cursize before writing (sv_main.c) and drop the
		 * effect; QC never went through any such check.  uhexen2-1izo.
		 *
		 * Threshold is the BUFFER end, not MAX_DATAGRAM.  MAX_DATAGRAM is
		 * 4096 and is what the engine's own writers respect, but the buffer
		 * is NET_MAXMESSAGE (32 KB) and QC writing between the two currently
		 * WORKS -- clamping to 4096 would break mods that do it today.  Only
		 * the case that currently crashes is changed.
		 *
		 * Once tripped, everything else this frame goes to the bin and the
		 * datagram is abandoned rather than truncated.  A half-written record
		 * left in sv.datagram would reach the client as a malformed svc and
		 * cost it the connection with "Illegible server message" -- no better
		 * than the crash.  Dropping the whole frame's broadcast traffic is
		 * one hitch of missing effects and is protocol-valid. */
		return SV_BroadcastDest ();

	case MSG_ONE:
		ent = PROG_TO_EDICT(*sv_globals.msg_entity);
		entnum = NUM_FOR_EDICT(ent);
		if (entnum < 1 || entnum > SV_MAXCLIENTS)
			PR_RunError ("%s: not a client", __thisfunc__);
		return &SV_NETMSG(svs.clients + (entnum - 1));

	case MSG_ALL:
		return &sv.reliable_datagram;

	case MSG_INIT:
		#ifdef H2W
		if (sv.state != ss_loading)
			PR_RunError ("%s: MSG_INIT can only be written in spawn functions", __thisfunc__);
		#else
		/* QC writing signon data.  The record's real length is not
		 * visible from here -- every PF_Write* arrives separately -- so
		 * reserve enough that any single one of them fits whole, long
		 * strings included.  A record QC assembles from several writes
		 * could still land either side of a buffer boundary; nothing
		 * shipped writes to MSG_INIT, and what this replaces was a
		 * fatal overflow.  uhexen2-z5wt. */
		SV_ReserveSignonSpace (1024);
		#endif
		return &sv.signon;

	#ifdef H2W
	case MSG_MULTICAST:
		return &sv.multicast;
	#endif

	default:
		PR_RunError ("%s: bad destination", __thisfunc__);
		break;
	}

	return NULL;
}

#ifndef H2W
/* The svc_temp_entity byte Quake's code last wrote (quake_tent.h, #1213):
 * the buffer and its size just after it, so the very next byte written to
 * that buffer is the type. */
static sizebuf_t	*pr_qtent_buf;
static int		pr_qtent_at = -1;

static int PR_QuakeTEntByte (sizebuf_t *buf, int value)
{
	if (buf == pr_qtent_buf && buf->cursize == pr_qtent_at)
		value = QuakeTEnt_ToWire (value);
	pr_qtent_buf = NULL;
	return value;
}

static void PR_QuakeTEntNote (sizebuf_t *buf, int value)
{
	if (value == svc_temp_entity && PR_InQuakeCode () && FS_QuakeMode () != FS_QUAKE_NONE)
	{
		pr_qtent_buf = buf;
		pr_qtent_at = buf->cursize;
	}
}
#endif

static void PF_WriteByte (void)
{
	sizebuf_t	*buf = WriteDest();
	int		value = G_FLOAT(OFS_PARM1);

#ifndef H2W
	value = PR_QuakeTEntByte (buf, value);
	MSG_WriteByte (buf, value);
	PR_QuakeTEntNote (buf, value);
#else
	MSG_WriteByte (buf, value);
#endif
}

static void PF_WriteChar (void)
{
	MSG_WriteChar (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteShort (void)
{
	MSG_WriteShort (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteLong (void)
{
	MSG_WriteLong (WriteDest(), G_FLOAT(OFS_PARM1));
}
#ifdef H2W
#define SV_WriteAngle MSG_WriteAngle
#endif


static void PF_WriteAngle (void)
{
	SV_WriteAngle (WriteDest(), G_FLOAT(OFS_PARM1));
}
#endif /* PR_EXEC_LIVE */

static void PF_WriteCoord (void)
{
	MSG_WriteCoord (WriteDest(), G_FLOAT(OFS_PARM1));
}

static void PF_WriteString (void)
{
#ifndef H2W
	/* Ironwail localises what Quake's progs write, too (#1291) */
	if (PF_QuakeProgs ())
	{
		MSG_WriteString (WriteDest(), LOC_GetString (G_STRING(OFS_PARM1)));
		return;
	}
#endif
	MSG_WriteString (WriteDest(), G_STRING(OFS_PARM1));
}

static void PF_WriteEntity (void)
{
	MSG_WriteShort (WriteDest(), G_EDICTNUM(OFS_PARM1));
}

//=============================================================================

static void PF_makestatic (void)
{
	edict_t	*ent;
	int		index;
#ifndef PR_EXEC_LIVE
	int		i;
#endif

	ent = G_EDICT(OFS_PARM0);

	#ifndef H2W
	#ifdef PR_EXEC_LIVE
	int reserve = VM_StaticReserve (PR_WIDE_ANGLES, &sv.num_static_entities);
	if (!reserve)
		Host_Error ("jsHexen2 protocol 19 supports only 256 static entities");
	SV_ReserveSignonSpace (reserve);
	#else
	/* Native 18-byte record (rounded up), or 27 with float angles. */
	if (H2_JSProtocol19 (sv_protocol) && ++sv.num_static_entities > 256)
		Host_Error ("jsHexen2 protocol 19 supports only 256 static entities");
	SV_ReserveSignonSpace (H2_JSProtocol19 (sv_protocol) ? 27 : 24);
	#endif
	#endif
	MSG_WriteByte (&sv.signon,svc_spawnstatic);

#if defined(H2W) && defined(VM_CALLBACKS)
	/* Keep the opcode already written, but no index or ED_Free on error. */
	extern int SV_TryModelIndex (const char *name, int *index);
	if (SV_TryModelIndex (PR_GetString(ent->v.model), &index))
		return;
#else
	index = SV_ModelIndex(PR_GetString(ent->v.model));
#endif

#ifdef PR_EXEC_LIVE
	VM_WriteStatic (&sv.signon, index, ent->v.frame, ent->v.colormap, ent->v.skin,
			ent->v.scale, ent->v.drawflags, ent->v.abslight,
			ent->v.origin, ent->v.angles, PR_WIDE_ANGLES);
#else
	MSG_WriteShort (&sv.signon, index);
	MSG_WriteByte (&sv.signon, ent->v.frame);
	MSG_WriteByte (&sv.signon, ent->v.colormap);
	MSG_WriteByte (&sv.signon, ent->v.skin);
	MSG_WriteByte (&sv.signon, (int)(ent->v.scale*100.0)&255);
	MSG_WriteByte (&sv.signon, ent->v.drawflags);
	MSG_WriteByte (&sv.signon, (int)(ent->v.abslight*255.0)&255);

	for (i = 0; i < 3; i++)
	{
		MSG_WriteCoord(&sv.signon, ent->v.origin[i]);
		SV_WriteAngle(&sv.signon, ent->v.angles[i]);
	}
#endif

// throw the entity away now
	ED_Free (ent);
}

//=============================================================================

#ifdef PR_EXEC_LIVE
extern void VM_SetSpawnParms (float *, const float *, size_t);
extern const char *VM_ChangeLevel (qboolean *, int, int, const float *, int);
extern float VM_Stof (const char *);
extern float VM_Sqrt (float);

static void PF_setspawnparms (void)
{
	int client = VM_ClientIndex (G_EDICTNUM(OFS_PARM0), SV_MAXCLIENTS);
	if (client < 0)
		PR_RunError ("Entity is not a client");
	VM_SetSpawnParms (sv_globals.parm, svs.clients[client].spawn_parms, NUM_SPAWN_PARMS);
}

static void PF_changelevel (void)
{
	int quake = PF_QuakeProgs ();
	const char *command = VM_ChangeLevel (&svs.changelevel_issued, PR_NET_HW, quake,
					    sv_globals.serverflags, SFL_NEW_UNIT | SFL_NEW_EPISODE);
	if (!command)
		return;
	if (quake)
		Cbuf_AddText (va("%s %s\n", command, G_STRING(OFS_PARM0)));
	else
		Cbuf_AddText (va("%s %s %s\n", command, G_STRING(OFS_PARM0), G_STRING(OFS_PARM1)));
}

#ifdef QUAKE2
struct vm_water {
	float movetype, health, deadflag, level, kind;
	float *flags, *air, *pain, *dmg, *dmgtime, *suit, *velocity;
	float damage;
	int phase, channel;
};
extern const char *VM_WaterMove (struct vm_water *, double, double);
extern float VM_Sin (float);
extern float VM_Cos (float);

static void PF_WaterMove (void)
{
	edict_t *self = PROG_TO_EDICT(*sv_globals.self);
	struct vm_water w = {
		self->v.movetype, self->v.health, self->v.deadflag,
		self->v.waterlevel, self->v.watertype, &self->v.flags,
		&self->v.air_finished, &self->v.pain_finished, &self->v.dmg,
		&self->v.dmgtime, &self->v.radsuit_finished, self->v.velocity,
		0, 0, 0
	};
	const char *sample;
	while ((sample = VM_WaterMove (&w, sv.time, host_frametime)) != NULL)
		SV_StartSound (self, w.channel, sample, 255, 1);
	G_FLOAT(OFS_RETURN) = w.damage;
}

static void PF_sin (void)
{
	G_FLOAT(OFS_RETURN) = VM_Sin (G_FLOAT(OFS_PARM0));
}

static void PF_cos (void)
{
	G_FLOAT(OFS_RETURN) = VM_Cos (G_FLOAT(OFS_PARM0));
}
#endif

#ifdef H2W
extern const char *VM_LogFrag (sizebuf_t *, int, const char *, const char *);
extern const char *VM_InfoKey (const char *(*)(const char *, const char *),
			       const char *, const char *, const char *);
extern int VM_NetInt (float);

static void PF_logfrag (void)
{
	int killer = VM_ClientIndex (G_EDICTNUM(OFS_PARM0), SV_MAXCLIENTS);
	int killed = VM_ClientIndex (G_EDICTNUM(OFS_PARM1), SV_MAXCLIENTS);
	const char *s;
	if (killer < 0 || killed < 0)
		return;
	s = VM_LogFrag (svs.log, svs.logsequence, svs.clients[killer].name, svs.clients[killed].name);
	if (sv_fraglogfile)
	{
		fprintf (sv_fraglogfile, "%s", s);
		fflush (sv_fraglogfile);
	}
}

static void PF_infokey (void)
{
	int entity = G_EDICTNUM(OFS_PARM0);
	int client = VM_ClientIndex (entity, SV_MAXCLIENTS);
	const char *key = G_STRING(OFS_PARM1);
	const char *info = !entity ? svs.info : client >= 0 ? svs.clients[client].userinfo : NULL;
	RETURN_STRING (VM_InfoKey (Info_ValueForKey, key, info, entity ? NULL : localinfo));
}

static void PF_multicast (void)
{
	SV_Multicast (G_VECTOR(OFS_PARM0), VM_NetInt (G_FLOAT(OFS_PARM1)));
}
#endif

static void PF_sqrt (void)
{
	G_FLOAT(OFS_RETURN) = VM_Sqrt (G_FLOAT(OFS_PARM0));
}
#else
/*
==============
PF_setspawnparms
==============
*/
static void PF_setspawnparms (void)
{
	edict_t	*ent;
	int		i;
	client_t	*client;

	ent = G_EDICT(OFS_PARM0);
	i = NUM_FOR_EDICT(ent);
	if (i < 1 || i > SV_MAXCLIENTS)
		PR_RunError ("Entity is not a client");

	// copy spawn parms out of the client_t
	client = svs.clients + (i-1);

	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		sv_globals.parm[i] = client->spawn_parms[i];
}

/*
==============
PF_changelevel
==============
*/
static void PF_changelevel (void)
{
	const char	*command;

	if (svs.changelevel_issued)
		return;
	svs.changelevel_issued = true;

#ifdef H2W
	// HW's map carries clients across every exit; only H2 has hub saves.
	command = "map";
#else
	if (PF_QuakeProgs ())
	{
		Cbuf_AddText (va("changelevel %s\n", G_STRING(OFS_PARM0)));
		return;
	}
	if ((int)*sv_globals.serverflags & (SFL_NEW_UNIT | SFL_NEW_EPISODE))
		command = "changelevel";
	else
		command = "changelevel2";
#endif
	Cbuf_AddText (va("%s %s %s\n", command, G_STRING(OFS_PARM0), G_STRING(OFS_PARM1)));
}

#ifdef QUAKE2

#define	CONTENT_WATER	-3
#define CONTENT_SLIME	-4
#define CONTENT_LAVA	-5

#define FL_IMMUNE_WATER	131072
#define	FL_IMMUNE_SLIME	262144
#define FL_IMMUNE_LAVA	524288

#define	CHAN_VOICE	2
#define	CHAN_BODY	4

#define	ATTN_NORM	1

static void PF_WaterMove (void)
{
	edict_t		*self;
	int			flags;
	int			waterlevel;
	int			watertype;
	float		drownlevel;
	float		damage = 0.0;

	self = PROG_TO_EDICT(*sv_globals.self);

	if (self->v.movetype == MOVETYPE_NOCLIP)
	{
		self->v.air_finished = sv.time + 12;
		G_FLOAT(OFS_RETURN) = damage;
		return;
	}

	if (self->v.health < 0)
	{
		G_FLOAT(OFS_RETURN) = damage;
		return;
	}

	if (self->v.deadflag == DEAD_NO)
		drownlevel = 3;
	else
		drownlevel = 1;

	flags = (int)self->v.flags;
	waterlevel = (int)self->v.waterlevel;
	watertype = (int)self->v.watertype;

	if (!(flags & (FL_IMMUNE_WATER + FL_GODMODE)))
	{
		if (((flags & FL_SWIM) && (waterlevel < drownlevel)) || (waterlevel >= drownlevel))
		{
			if (self->v.air_finished < sv.time)
			{
				if (self->v.pain_finished < sv.time)
				{
					self->v.dmg = self->v.dmg + 2;
					if (self->v.dmg > 15)
						self->v.dmg = 10;
//					T_Damage (self, world, world, self.dmg, 0, FALSE);
					damage = self->v.dmg;
					self->v.pain_finished = sv.time + 1.0;
				}
			}
		}
		else
		{
			if (self->v.air_finished < sv.time)
				SV_StartSound (self, CHAN_VOICE, "raven/gasp2.wav", 255, ATTN_NORM);
			else if (self->v.air_finished < sv.time + 9)
				SV_StartSound (self, CHAN_VOICE, "raven/gasp1.wav", 255, ATTN_NORM);
			self->v.air_finished = sv.time + 12.0;
			self->v.dmg = 2;
		}
	}

	if (!waterlevel)
	{
		if (flags & FL_INWATER)
		{
			// play leave water sound
			SV_StartSound (self, CHAN_BODY, "raven/outwater.wav", 255, ATTN_NORM);
			self->v.flags = (float)(flags &~FL_INWATER);
		}
		self->v.air_finished = sv.time + 12.0;
		G_FLOAT(OFS_RETURN) = damage;
		return;
	}

	if (watertype == CONTENT_LAVA)
	{	// do damage
		if (!(flags & (FL_IMMUNE_LAVA + FL_GODMODE)))
		{
			if (self->v.dmgtime < sv.time)
			{
				if (self->v.radsuit_finished < sv.time)
					self->v.dmgtime = sv.time + 0.2;
				else
					self->v.dmgtime = sv.time + 1.0;
//				T_Damage (self, world, world, 10*self.waterlevel, 0, TRUE);
				damage = (float)(10*waterlevel);
			}
		}
	}
	else if (watertype == CONTENT_SLIME)
	{	// do damage
		if (!(flags & (FL_IMMUNE_SLIME + FL_GODMODE)))
		{
			if (self->v.dmgtime < sv.time && self->v.radsuit_finished < sv.time)
			{
				self->v.dmgtime = sv.time + 1.0;
//				T_Damage (self, world, world, 4*self.waterlevel, 0, TRUE);
				damage = (float)(4*waterlevel);
			}
		}
	}

	if ( !(flags & FL_INWATER) )
	{
// player enter water sound
		if (watertype == CONTENT_LAVA)
			SV_StartSound (self, CHAN_BODY, "raven/inlava.wav", 255, ATTN_NORM);
		else if (watertype == CONTENT_WATER)
			SV_StartSound (self, CHAN_BODY, "raven/inh2o.wav", 255, ATTN_NORM);
		else if (watertype == CONTENT_SLIME)
			SV_StartSound (self, CHAN_BODY, "player/slimbrn1.wav", 255, ATTN_NORM);

		self->v.flags = (float)(flags | FL_INWATER);
		self->v.dmgtime = 0;
	}

	if (! (flags & FL_WATERJUMP) )
	{
//		self.velocity = self.velocity - 0.8*self.waterlevel*frametime*self.velocity;
		VectorMA (self->v.velocity, -0.8 * self->v.waterlevel * host_frametime, self->v.velocity, self->v.velocity);
	}

	G_FLOAT(OFS_RETURN) = damage;
}


static void PF_sin (void)
{
	G_FLOAT(OFS_RETURN) = sin(G_FLOAT(OFS_PARM0));
}

static void PF_cos (void)
{
	G_FLOAT(OFS_RETURN) = cos(G_FLOAT(OFS_PARM0));
}
#endif	/* QUAKE2 */

#ifdef H2W
/*
==============
PF_logfrag

logfrag (killer, killee)
==============
*/
static void PF_logfrag (void)
{
	edict_t	*ent1, *ent2;
	int		e1, e2;
	char	*s;

	ent1 = G_EDICT(OFS_PARM0);
	ent2 = G_EDICT(OFS_PARM1);

	e1 = NUM_FOR_EDICT(ent1);
	e2 = NUM_FOR_EDICT(ent2);

	if (e1 < 1 || e1 > SV_MAXCLIENTS ||
	    e2 < 1 || e2 > SV_MAXCLIENTS)
		return;

	s = va("\\%s\\%s\\\n",svs.clients[e1-1].name, svs.clients[e2-1].name);

	SZ_Print (&svs.log[svs.logsequence&1], s);
	if (sv_fraglogfile)
	{
		fprintf (sv_fraglogfile, "%s", s);
		fflush (sv_fraglogfile);
	}
}


/*
==============
PF_infokey

string(entity e, string key) infokey
==============
*/
static void PF_infokey (void)
{
	edict_t		*e;
	int		e1;
	const char	*value;
	const char	*key;

	e = G_EDICT(OFS_PARM0);
	e1 = NUM_FOR_EDICT(e);
	key = G_STRING(OFS_PARM1);

	if (e1 == 0)
	{
		value = Info_ValueForKey (svs.info, key);
		if (!*value)
			value = Info_ValueForKey(localinfo, key);
	}
	else if (e1 <= SV_MAXCLIENTS)
		value = Info_ValueForKey (svs.clients[e1-1].userinfo, key);
	else
		value = "";

	RETURN_STRING(value);
}


/*
==============
PF_multicast

void(vector where, float set) multicast
==============
*/
static void PF_multicast (void)
{
	float	*o;
	int		to;

	o = G_VECTOR(OFS_PARM0);
	to = G_FLOAT(OFS_PARM1);

	SV_Multicast (o, to);
}
#endif /* H2W */

static void PF_sqrt (void)
{
	G_FLOAT(OFS_RETURN) = sqrt(G_FLOAT(OFS_PARM0));
}
#endif /* PR_EXEC_LIVE */

/* HexenWorld's #101; Quake's progs reach it as #81 (PF_QuakeStof, #1291). */
static void PF_stof (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Stof (G_STRING(OFS_PARM0));
#else
	G_FLOAT(OFS_RETURN) = atof (G_STRING(OFS_PARM0));
#endif
}

static void PF_Fixme (void)
{
	PR_RunError ("unimplemented builtin");
}


static void PF_plaque_draw (void)
{
#ifdef PR_EXEC_LIVE
	extern int VM_Plaque (float, int, int *);
	int idx;
	if (!VM_Plaque (G_FLOAT(OFS_PARM1), host_string_count, &idx))
#else
	int idx = (int) G_FLOAT(OFS_PARM1);

	/* 0 means "clear the plaquemessage", hence
	 * the check for idx < 0 and NOT for idx < 1 */
	if (idx < 0 || idx > host_string_count)
#endif
	{
		PR_RunError ("%s: unexpected index %d (host_string_count: %d)",
					__thisfunc__, idx, host_string_count);
	}

	MSG_WriteByte (WriteDest(), svc_plaque);
	MSG_WriteShort (WriteDest(), idx);
}

#ifdef PR_EXEC_LIVE
struct vm_rain {
	vec3_t origin;
	int x, y, color, count;
};
extern struct vm_rain VM_Rain (const float *, const float *, const float *, float, float);
extern void VM_WriteRain (sizebuf_t *, int, const struct vm_rain *, const float *, int);
extern void VM_ParticleExplosion (sizebuf_t *, int, const float *, float, float, float);

static void PF_rain_go (void)
{
	struct vm_rain rain = VM_Rain (G_VECTOR(OFS_PARM0), G_VECTOR(OFS_PARM1),
				       G_VECTOR(OFS_PARM3), G_FLOAT(OFS_PARM4), G_FLOAT(OFS_PARM5));
#ifdef H2W
	SV_StartRainEffect (rain.origin, G_VECTOR(OFS_PARM2), rain.x, rain.y, rain.color, rain.count);
#else
	VM_WriteRain (SV_BroadcastDest (), svc_raineffect, &rain, G_VECTOR(OFS_PARM2), PR_WIDE_ANGLES);
#endif
}

static void PF_particleexplosion (void)
{
	VM_ParticleExplosion (SV_BroadcastDest (), svc_particle_explosion, G_VECTOR(OFS_PARM0),
			      G_FLOAT(OFS_PARM1), G_FLOAT(OFS_PARM2), G_FLOAT(OFS_PARM3));
}
#undef PR_NET_HW
#undef PR_WIDE_ANGLES
#else
static void PF_rain_go (void)
{
	float	*min_org, *max_org, *e_size;
	float	*dir;
	vec3_t	org;
	int	color, count, x_dir, y_dir;

	min_org = G_VECTOR (OFS_PARM0);
	max_org = G_VECTOR (OFS_PARM1);
	e_size  = G_VECTOR (OFS_PARM2);
	dir	= G_VECTOR (OFS_PARM3);
	color	= G_FLOAT (OFS_PARM4);
	count	= G_FLOAT (OFS_PARM5);

	org[0] = min_org[0];
	org[1] = min_org[1];
	org[2] = max_org[2];

	x_dir = dir[0];
	y_dir = dir[1];

	#ifndef H2W
	{
	sizebuf_t *dg = SV_BroadcastDest ();
	MSG_WriteByte (dg, svc_raineffect);
	MSG_WriteCoord (dg, org[0]);
	MSG_WriteCoord (dg, org[1]);
	MSG_WriteCoord (dg, org[2]);
	MSG_WriteCoord (dg, e_size[0]);
	MSG_WriteCoord (dg, e_size[1]);
	MSG_WriteCoord (dg, e_size[2]);
	SV_WriteAngle (dg, x_dir);
	SV_WriteAngle (dg, y_dir);
	MSG_WriteShort (dg, color);
	MSG_WriteShort (dg, count);
	}
	#else
	SV_StartRainEffect (org, e_size, x_dir, y_dir, color, count);
	#endif
}

static void PF_particleexplosion (void)
{
	float *org;
	int color, radius, counter;
	sizebuf_t *dg;

	org = G_VECTOR(OFS_PARM0);
	color = G_FLOAT(OFS_PARM1);
	radius = G_FLOAT(OFS_PARM2);
	counter = G_FLOAT(OFS_PARM3);

	dg = SV_BroadcastDest ();
	MSG_WriteByte(dg, svc_particle_explosion);
	MSG_WriteCoord(dg, org[0]);
	MSG_WriteCoord(dg, org[1]);
	MSG_WriteCoord(dg, org[2]);
	MSG_WriteShort(dg, color);
	MSG_WriteShort(dg, radius);
	MSG_WriteShort(dg, counter);
}
#endif /* PR_EXEC_LIVE: network */

#ifndef H2W
/* jsHexen2 overloads #67 only for a live chase.  In particular the world
 * argument means "lost sight", not "head for the world origin".  Never
 * inspect the old parameter slots for a one-argument movetogoal. */
#ifdef PR_EXEC_LIVE
struct vm_goal_rules { int step, onground, partial, fly, swim; };
struct vm_goal { int action, visible; const float *destination; };
enum { VM_GOAL_CLASSIC, VM_GOAL_REJECT, VM_GOAL_PURSUE };
extern struct vm_goal VM_Pursuit (const struct vm_goal_rules *, const float *,
		int, float, float, int, int, int, int);
#endif

static int PF_TryMoveToGoal (void)
{
	edict_t		*ent, *enemy;
	dfunction_t	*oldf;
	int		oldself, visible;
	const float	*destination;
#ifdef PR_EXEC_LIVE
	static const struct vm_goal_rules rules = {
		MOVETYPE_STEP, FL_ONGROUND, FL_PARTIALGROUND, FL_FLY, FL_SWIM
	};
	struct vm_goal goal;
#else
	int		flags, target;
#endif
	float		dist;

	if ((pr_argc != 2 && pr_argc != 3) || !Cvar_VariableValue ("jsp_monstermovement"))
		goto classic;

	oldself = *sv_globals.self;
	ent = PROG_TO_EDICT(oldself);
#ifdef PR_EXEC_LIVE
	goal = VM_Pursuit (&rules, G_VECTOR(OFS_PARM0), pr_argc, ent->v.flags, ent->v.movetype,
			   ent->v.enemy, ent->v.goalentity, pr_edict_size, sv.num_edicts);
	if (goal.action == VM_GOAL_CLASSIC)
		goto classic;
	G_FLOAT(OFS_RETURN) = 0;
	if (goal.action == VM_GOAL_REJECT)
		return 0;
	dist = G_FLOAT(OFS_PARM0);
	visible = goal.visible;
	destination = goal.destination;
#else
	flags = (int)ent->v.flags;
	target = G_INT(OFS_PARM1);
	dist = G_FLOAT(OFS_PARM0);
	if (dist <= 0 || ent->v.enemy != ent->v.goalentity ||
	    (target && target != ent->v.enemy) ||
	    (pr_argc == 2 ? (ent->v.movetype != MOVETYPE_STEP || !(flags & FL_ONGROUND) ||
			     (flags & (FL_PARTIALGROUND | FL_FLY | FL_SWIM)))
			  : (!target || !(flags & FL_FLY) || (flags & FL_SWIM))))
		goto classic;

	G_FLOAT(OFS_RETURN) = 0;
	if (ent->v.enemy <= 0 || ent->v.enemy % pr_edict_size ||
	    ent->v.enemy / pr_edict_size >= sv.num_edicts)
		return 0;
	visible = target != 0;
	destination = pr_argc == 3 ? G_VECTOR(OFS_PARM2) : NULL;
#endif
	enemy = PROG_TO_EDICT(ent->v.enemy);
	if (enemy->free)
		return 0;

	/* Linking the accepted step can run trigger code, as in PF_walkmove. */
	oldf = pr_xfunction;
#ifdef VM_CALLBACKS
	int moved;
	if (Move_TryPursueGoal (ent, enemy, dist, visible, destination, &moved))
		return 1;
	G_FLOAT(OFS_RETURN) = moved;
#else
	G_FLOAT(OFS_RETURN) = SV_PursueGoal (ent, enemy, dist, visible, destination);
#endif
	pr_xfunction = oldf;
	*sv_globals.self = oldself;
	return 0;

classic:
#ifdef VM_CALLBACKS
	return Move_TryMoveToGoal ();
#else
	SV_MoveToGoal ();
	return 0;
#endif
}

#ifndef VM_CALLBACKS
static void PF_movetogoal (void)
{
	/* The live void ABI cannot return cancellation. */
	PF_TryMoveToGoal ();
}
#endif
#endif

#ifdef PR_EXEC_LIVE
extern int VM_MoveStep (const float *, float *);
#endif

static void PF_movestep (void)
{
	vec3_t v;
	edict_t	*ent;
	dfunction_t	*oldf;
	int	oldself;
	qboolean set_trace;

	ent = PROG_TO_EDICT(*sv_globals.self);

#ifdef PR_EXEC_LIVE
	set_trace = VM_MoveStep (G_VECTOR(OFS_PARM0), v);
#else
	v[0] = G_FLOAT(OFS_PARM0);
	v[1] = G_FLOAT(OFS_PARM1);
	v[2] = G_FLOAT(OFS_PARM2);
	set_trace = G_FLOAT(OFS_PARM3);
#endif

// save program state, because SV_movestep may call other progs
	oldf = pr_xfunction;
	oldself = *sv_globals.self;

	G_INT(OFS_RETURN) = SV_movestep (ent, v, false, true, set_trace);

// restore program state
	pr_xfunction = oldf;
	*sv_globals.self = oldself;
}


static void PF_Cos (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Degrees (G_FLOAT(OFS_PARM0), false);
#else
	float angle;

	angle = G_FLOAT(OFS_PARM0);

	angle = angle * M_PI * 2 / 360;

	G_FLOAT(OFS_RETURN) = cos(angle);
#endif
}

static void PF_Sin (void)
{
#ifdef PR_EXEC_LIVE
	G_FLOAT(OFS_RETURN) = VM_Degrees (G_FLOAT(OFS_PARM0), true);
#else
	float angle;

	angle = G_FLOAT(OFS_PARM0);

	angle = angle * M_PI * 2 / 360;

	G_FLOAT(OFS_RETURN) = sin(angle);
#endif
}

/* #63 advances, #65 rewinds. Only HexenWorld's advance accepts a
 * descending range, and it reports a wrap for every one-frame range. */
static void PF_StepFrame (qboolean rewind)
{
#ifdef PR_EXEC_LIVE
	edict_t *ent = PROG_TO_EDICT (*sv_globals.self);
#ifdef H2W
	const int hw = 1;
#else
	const int hw = 0;
#endif
	G_FLOAT(OFS_RETURN) = VM_Frame (&ent->v.frame, G_FLOAT(OFS_PARM0), G_FLOAT(OFS_PARM1), rewind, hw);
#else
	edict_t *ent = PROG_TO_EDICT (*sv_globals.self);
	float start = G_FLOAT(OFS_PARM0);
	float end = G_FLOAT(OFS_PARM1);
	float frame = ent->v.frame;

#ifdef H2W
	if (!rewind)
	{
		if (start > end)
			rewind = true;
		else if (!(start < end))
		{
			ent->v.frame = frame == end ? start : end;
			G_FLOAT(OFS_RETURN) = 1;
			return;
		}
	}
#endif
	if (rewind ? (frame > start || frame < end) : (frame < start || frame > end))
	{
		ent->v.frame = start;
		G_FLOAT(OFS_RETURN) = 0;
	}
	else if (frame == end)
	{
		ent->v.frame = start;
		G_FLOAT(OFS_RETURN) = 1;
	}
	else
	{
		ent->v.frame += rewind ? -1 : 1;
		G_FLOAT(OFS_RETURN) = ent->v.frame == end ? 2 : 0;
	}
#endif
}

static void PF_AdvanceFrame (void)
{
	PF_StepFrame (false);
}

static void PF_RewindFrame (void)
{
	PF_StepFrame (true);
}

#define WF_NORMAL_ADVANCE	0
#define WF_CYCLE_STARTED	1
#define WF_CYCLE_WRAPPED	2
#define WF_LAST_FRAME		3

static void PF_advanceweaponframe (void)
{
#ifdef PR_EXEC_LIVE
	edict_t *ent = PROG_TO_EDICT (*sv_globals.self);
	G_FLOAT(OFS_RETURN) = VM_WeaponFrame (&ent->v.weaponframe, G_FLOAT(OFS_PARM0), G_FLOAT(OFS_PARM1));
#else
	edict_t *ent;
	float startframe, endframe;
	float state;

	ent = PROG_TO_EDICT(*sv_globals.self);
	startframe = G_FLOAT(OFS_PARM0);
	endframe = G_FLOAT(OFS_PARM1);

	if ( (endframe > startframe && (ent->v.weaponframe > endframe || ent->v.weaponframe < startframe)) ||
		(endframe < startframe && (ent->v.weaponframe < endframe || ent->v.weaponframe > startframe)) )
	{
		ent->v.weaponframe=startframe;
		state = WF_CYCLE_STARTED;
	}
	else if (ent->v.weaponframe==endframe)
	{
		ent->v.weaponframe=startframe;
		state = WF_CYCLE_WRAPPED;
	}
	else
	{
		if (startframe > endframe)
			ent->v.weaponframe = ent->v.weaponframe - 1;
		else if (startframe < endframe)
			ent->v.weaponframe = ent->v.weaponframe + 1;

		if (ent->v.weaponframe==endframe)
			state = WF_LAST_FRAME;
		else
			state = WF_NORMAL_ADVANCE;
	}

	G_FLOAT(OFS_RETURN) = state;
#endif
}

static void PF_starteffect (void)
{
	#ifndef H2W
	SV_ParseEffect(&sv.reliable_datagram);
	#else
	SV_ParseEffect(NULL);
	#endif
}

/* Class and effect builtins. Keep the C writers as the differential oracle
 * (also the protocol contract read by hw_ce_layout_check.py). */
#ifndef PR_EXEC_LIVE
static void PF_setclass (void)
{
	float		newclass;
	int			entnum;
	edict_t	*e;
	client_t	*client, *old;
	#ifdef H2W
	char		temp[1024];
	#endif

	entnum = G_EDICTNUM(OFS_PARM0);
	e = G_EDICT(OFS_PARM0);
	newclass = G_FLOAT(OFS_PARM1);

	if (entnum < 1 || entnum > SV_MAXCLIENTS)
	{
		Con_Printf ("tried to change class of a non-client\n");
		return;
	}

	client = &svs.clients[entnum-1];

	old = host_client;
	host_client = client;
	#ifndef H2W
	Host_ClientCommands ("playerclass %i\n", (int)newclass);
	host_client = old;
	#else
	if (newclass > CLASS_DEMON && (dmMode.integer != DM_SIEGE || !SV_PROGS_HAVE_SIEGE))
		newclass = CLASS_PALADIN;
	#endif

	/* Apply immediately, before the client can echo the command. */
	e->v.playerclass = newclass;
	client->playerclass = newclass;
	#ifdef H2W

	sprintf(temp,"%d",(int)newclass);
	Info_SetValueForKey (host_client->userinfo, "playerclass", temp, MAX_INFO_STRING);
	// no copy of the userinfo's name into host_client->name here: it is
	// SV_ExtractFromUserinfo's, deduplicated, and the userinfo cannot always
	// hold that name, so the copy brought a duplicate back on spawn (#679)
	host_client->sendinfo = true;

	//update everyone else about playerclass change
	MSG_WriteByte (&sv.reliable_datagram, svc_updatepclass);
	MSG_WriteByte (&sv.reliable_datagram, entnum - 1);
	MSG_WriteByte (&sv.reliable_datagram, ((host_client->playerclass<<5)|((int)e->v.level&31)));
	host_client = old;
	#endif      /* H2W */
}

#if defined(H2W)
static void PF_setsiegeteam (void)
{
	float		newteam;
	int		entnum;
	edict_t		*e;
	client_t	*client,*old;
//	char		temp[1024];

	if (! SV_PROGS_HAVE_SIEGE)	/* paranoia? */
		return;

	entnum = G_EDICTNUM(OFS_PARM0);
	e = G_EDICT(OFS_PARM0);
	newteam = G_FLOAT(OFS_PARM1);

	if (entnum < 1 || entnum > SV_MAXCLIENTS)
	{
		Con_Printf ("tried to change siege_team of a non-client\n");
		return;
	}

	client = &svs.clients[entnum-1];

	old = host_client;
	host_client = client;

	e->v.siege_team = newteam;
	host_client->siege_team = newteam;

//???
//	sprintf(temp,"%d",(int)newteam);
//	Info_SetValueForKey (host_client->userinfo, "playerclass", temp, MAX_INFO_STRING);
//	q_strlcpy (host_client->name, Info_ValueForKey(host_client->userinfo, "name"), sizeof(host_client->name));
//	host_client->sendinfo = true;

	//update everyone else about playerclass change
	MSG_WriteByte (&sv.reliable_datagram, svc_updatesiegeteam);
	MSG_WriteByte (&sv.reliable_datagram, entnum - 1);
	MSG_WriteByte (&sv.reliable_datagram, host_client->siege_team);
	host_client = old;
}

static void PF_updateSiegeInfo (void)
{
	int			j;
	client_t	*client;

	for (j = 0, client = svs.clients; j < SV_MAXCLIENTS; j++, client++)
	{
		if (client->state < cs_connected)
			continue;
		MSG_WriteByte (&SV_NETMSG(client), svc_updatesiegeinfo);
		MSG_WriteByte (&SV_NETMSG(client), (int)ceil(timelimit.value));
		MSG_WriteByte (&SV_NETMSG(client), (int)ceil(fraglimit.value));
	}
}
#endif /* H2W */

static void PF_endeffect (void)
{
	int idx;
	sizebuf_t *msg;

	/* The index handed back to QC by starteffect is trusted on return;
	 * check it (as a float, before the cast) rather than indexing
	 * sv.Effects with whatever the QC passes.  Same in turneffect and
	 * updateeffect below. */
	if (!(G_FLOAT(OFS_PARM1) >= 0 && G_FLOAT(OFS_PARM1) < MAX_EFFECTS))
		return;
	idx = G_FLOAT(OFS_PARM1);

	if (!sv.Effects[idx].type)
		return;

	sv.Effects[idx].type = 0;
	#ifndef H2W
	msg = &sv.reliable_datagram;
	#else
	msg = &sv.multicast;
	#endif
	MSG_WriteByte (msg, svc_end_effect);
	MSG_WriteByte (msg, idx);
	#ifdef H2W
	SV_Multicast (vec3_origin, MULTICAST_ALL_R);
	#endif
}

#if defined(H2W)
static void PF_turneffect (void)
{
	float *dir, *pos;
	int idx;

	if (!(G_FLOAT(OFS_PARM0) >= 0 && G_FLOAT(OFS_PARM0) < MAX_EFFECTS))
		return;
	idx = G_FLOAT(OFS_PARM0);
	pos = G_VECTOR(OFS_PARM1);
	dir = G_VECTOR(OFS_PARM2);

	if (!sv.Effects[idx].type)
		return;
	VectorCopy(pos, sv.Effects[idx].ef.Missile.origin);
	VectorCopy(dir, sv.Effects[idx].ef.Missile.velocity);

	MSG_WriteByte (&sv.multicast, svc_turn_effect);
	MSG_WriteByte (&sv.multicast, idx);
	MSG_WriteFloat(&sv.multicast, sv.time);
	MSG_WriteCoord(&sv.multicast, pos[0]);
	MSG_WriteCoord(&sv.multicast, pos[1]);
	MSG_WriteCoord(&sv.multicast, pos[2]);
	MSG_WriteCoord(&sv.multicast, dir[0]);
	MSG_WriteCoord(&sv.multicast, dir[1]);
	MSG_WriteCoord(&sv.multicast, dir[2]);

	SV_MulticastSpecific (sv.Effects[idx].client_list, true);
}

static void PF_updateeffect (void)
//type-specific what this will send
{
	int idx, type, cmd;
	vec3_t tvec;

	// the effect we're lookin to change is parm 0
	if (!(G_FLOAT(OFS_PARM0) >= 0 && G_FLOAT(OFS_PARM0) < MAX_EFFECTS))
		return;
	idx = G_FLOAT(OFS_PARM0);
	// the type of effect that it had better be is parm 1
	type = G_FLOAT(OFS_PARM1);

	if (!sv.Effects[idx].type)
		return;

	if (sv.Effects[idx].type != type)
		return;

	//common writing--PLEASE use sent type when determining
	// how much and what to read, so it's safe
	MSG_WriteByte (&sv.multicast, svc_update_effect);
	MSG_WriteByte (&sv.multicast, idx);
	//paranoia alert--make sure client reads the correct number of bytes
	MSG_WriteByte (&sv.multicast, type);

	switch (type)
	{
	case CE_SCARABCHAIN:
		//new ent to be attached to--pass in 0 for chain retract
		sv.Effects[idx].ef.Chain.owner = G_INT(OFS_PARM2) & 0x0fff;
		sv.Effects[idx].ef.Chain.material = G_INT(OFS_PARM2) >> 12;

		if (sv.Effects[idx].ef.Chain.owner)
			sv.Effects[idx].ef.Chain.state = 1;
		else
			sv.Effects[idx].ef.Chain.state = 2;

		MSG_WriteShort (&sv.multicast, G_EDICTNUM(OFS_PARM2));
		break;
	case CE_HWSHEEPINATOR:
	case CE_HWXBOWSHOOT:
		cmd = G_FLOAT(OFS_PARM2);
		MSG_WriteByte (&sv.multicast, cmd);
		if (cmd & 1)
		{
			sv.Effects[idx].ef.Xbow.activebolts &= ~(1 << ((cmd >> 4) & 7));
			MSG_WriteCoord (&sv.multicast, G_FLOAT(OFS_PARM3));
		}
		else
		{
			sv.Effects[idx].ef.Xbow.vel[(cmd >> 4) & 7][0] = G_FLOAT(OFS_PARM3);
			sv.Effects[idx].ef.Xbow.vel[(cmd >> 4) & 7][1] = G_FLOAT(OFS_PARM4);
			sv.Effects[idx].ef.Xbow.vel[(cmd >> 4) & 7][2] = 0;

			MSG_WriteAngle (&sv.multicast, G_FLOAT(OFS_PARM3));
			MSG_WriteAngle (&sv.multicast, G_FLOAT(OFS_PARM4));
			if (cmd & 128)//send origin too
			{
				sv.Effects[idx].ef.Xbow.turnedbolts |= 1 << ((cmd >> 4) & 7);
				VectorCopy(G_VECTOR(OFS_PARM5), sv.Effects[idx].ef.Xbow.origin[(cmd >> 4) & 7]);
				MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Xbow.origin[(cmd >> 4) & 7][0]);
				MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Xbow.origin[(cmd >> 4) & 7][1]);
				MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Xbow.origin[(cmd >> 4) & 7][2]);
			}
		}
		break;
	case CE_HWDRILLA:
		cmd = G_FLOAT(OFS_PARM2);
		MSG_WriteByte(&sv.multicast, cmd);
		if (cmd == 0)
		{
			VectorCopy(G_VECTOR(OFS_PARM3), tvec);
			MSG_WriteCoord (&sv.multicast, tvec[0]);
			MSG_WriteCoord (&sv.multicast, tvec[1]);
			MSG_WriteCoord (&sv.multicast, tvec[2]);
			MSG_WriteByte (&sv.multicast, G_FLOAT(OFS_PARM4));
		}
		else
		{
			sv.Effects[idx].ef.Missile.angle[0] = G_FLOAT(OFS_PARM3);
			MSG_WriteAngle (&sv.multicast, G_FLOAT(OFS_PARM3));
			sv.Effects[idx].ef.Missile.angle[1] = G_FLOAT(OFS_PARM4);
			MSG_WriteAngle (&sv.multicast, G_FLOAT(OFS_PARM4));

			VectorCopy(G_VECTOR(OFS_PARM5), sv.Effects[idx].ef.Missile.origin);
			MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Missile.origin[0]);
			MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Missile.origin[1]);
			MSG_WriteCoord (&sv.multicast, sv.Effects[idx].ef.Missile.origin[2]);
		}
		break;
	}

	SV_MulticastSpecific (sv.Effects[idx].client_list, true);
}
#endif /* H2W */
#else /* PR_EXEC_LIVE */
extern int VM_EffectPrecache (const char *name, const char *const *names, int first, int count);
extern int VM_EffectSlot (float raw, int count, void *slots, size_t stride, size_t kind,
			 const float *expected, int end);
#ifdef H2W
_Static_assert (CLASS_DEMON == 5 && CLASS_PALADIN == 1, "VM_HWClass");
extern float VM_HWClass (float requested, int siege_mode, int siege_fields);
extern int VM_ClassByte (int playerclass, float level);
extern int VM_SiegeLimit (float limit);
#endif

static void PF_setclass (void)
{
	int slot = VM_ClientIndex (G_EDICTNUM(OFS_PARM0), SV_MAXCLIENTS);
	edict_t *e = G_EDICT(OFS_PARM0);
	float newclass = G_FLOAT(OFS_PARM1);
	client_t *client, *old;
#ifdef H2W
	char temp[32];
#endif
	if (slot < 0)
	{
		Con_Printf ("tried to change class of a non-client\n");
		return;
	}
	old = host_client;
	host_client = client = &svs.clients[slot];
#ifdef H2W
	newclass = VM_HWClass (newclass, dmMode.integer == DM_SIEGE, SV_PROGS_HAVE_SIEGE != NULL);
#else
	Host_ClientCommands ("playerclass %i\n", (int)newclass);
	host_client = old;
#endif
	/* Apply immediately, before the client can echo the command. */
	e->v.playerclass = newclass;
	client->playerclass = newclass;
#ifdef H2W
	sprintf (temp, "%d", client->playerclass);
	/* Only SV_ExtractFromUserinfo owns the deduplicated name (#679). */
	Info_SetValueForKey (client->userinfo, "playerclass", temp, MAX_INFO_STRING);
	client->sendinfo = true;
	MSG_WriteByte (&sv.reliable_datagram, svc_updatepclass);
	MSG_WriteByte (&sv.reliable_datagram, slot);
	MSG_WriteByte (&sv.reliable_datagram, VM_ClassByte (client->playerclass, e->v.level));
	host_client = old;
#endif
}

#ifdef H2W
static void PF_setsiegeteam (void)
{
	int slot;
	client_t *old;
	if (!SV_PROGS_HAVE_SIEGE)
		return;
	slot = VM_ClientIndex (G_EDICTNUM(OFS_PARM0), SV_MAXCLIENTS);
	if (slot < 0)
	{
		Con_Printf ("tried to change siege_team of a non-client\n");
		return;
	}
	old = host_client;
	host_client = &svs.clients[slot];
	G_EDICT(OFS_PARM0)->v.siege_team = G_FLOAT(OFS_PARM1);
	host_client->siege_team = G_FLOAT(OFS_PARM1);
	MSG_WriteByte (&sv.reliable_datagram, svc_updatesiegeteam);
	MSG_WriteByte (&sv.reliable_datagram, slot);
	MSG_WriteByte (&sv.reliable_datagram, host_client->siege_team);
	host_client = old;
}

static void PF_updateSiegeInfo (void)
{
	int i;
	for (i = 0; i < SV_MAXCLIENTS; ++i)
	{
		client_t *client = &svs.clients[i];
		if (client->state < cs_connected)
			continue;
		MSG_WriteByte (&SV_NETMSG(client), svc_updatesiegeinfo);
		MSG_WriteByte (&SV_NETMSG(client), VM_SiegeLimit (timelimit.value));
		MSG_WriteByte (&SV_NETMSG(client), VM_SiegeLimit (fraglimit.value));
	}
}
#endif

static int PF_EffectSlot (float raw, const float *expected, int end)
{
	return VM_EffectSlot (raw, MAX_EFFECTS, sv.Effects, sizeof(sv.Effects[0]),
			      offsetof(struct EffectT, type), expected, end);
}

static void PF_endeffect (void)
{
	int idx = PF_EffectSlot (G_FLOAT(OFS_PARM1), NULL, true);
#ifdef H2W
	sizebuf_t *msg = &sv.multicast;
#else
	sizebuf_t *msg = &sv.reliable_datagram;
#endif
	if (idx < 0)
		return;
	MSG_WriteByte (msg, svc_end_effect);
	MSG_WriteByte (msg, idx);
#ifdef H2W
	SV_Multicast (vec3_origin, MULTICAST_ALL_R);
#endif
}

#ifdef H2W
extern void VM_TurnEffect (float *origin, float *velocity, const float *pos, const float *dir);

static void PF_EffectCoords (const float *v)
{
	MSG_WriteCoord (&sv.multicast, v[0]);
	MSG_WriteCoord (&sv.multicast, v[1]);
	MSG_WriteCoord (&sv.multicast, v[2]);
}

static void PF_turneffect (void)
{
	int idx = PF_EffectSlot (G_FLOAT(OFS_PARM0), NULL, false);
	if (idx < 0)
		return;
	VM_TurnEffect (sv.Effects[idx].ef.Missile.origin, sv.Effects[idx].ef.Missile.velocity,
		       G_VECTOR(OFS_PARM1), G_VECTOR(OFS_PARM2));
	MSG_WriteByte (&sv.multicast, svc_turn_effect);
	MSG_WriteByte (&sv.multicast, idx);
	MSG_WriteFloat (&sv.multicast, sv.time);
	PF_EffectCoords (G_VECTOR(OFS_PARM1));
	PF_EffectCoords (G_VECTOR(OFS_PARM2));
	SV_MulticastSpecific (sv.Effects[idx].client_list, true);
}

typedef struct {
	size_t owner, material, state, active, turned, vel, origin, missile_angle, missile_origin;
} pr_effect_fields_t;

typedef union {
	int octet;
	float scalar;
	const float *position;
} pr_effect_value_t;

enum { EF_DONE, EF_BYTE, EF_ENTITY, EF_ANGLE, EF_COORD, EF_POSITION };
extern int VM_EffectWrite (const pr_effect_fields_t *fields, void *slot, int kind,
			   const float *parm2, int step, pr_effect_value_t *out);

_Static_assert (CE_SCARABCHAIN == 49 && CE_HWSHEEPINATOR == 44 &&
		CE_HWXBOWSHOOT == 52 && CE_HWDRILLA == 54, "VM_EffectWrite types");
_Static_assert (OFS_PARM3 == OFS_PARM2 + 3 && OFS_PARM4 == OFS_PARM2 + 6 &&
		OFS_PARM5 == OFS_PARM2 + 9, "VM_EffectWrite vectors");
/* Command bits 4..6 select a vector in the effect's storage, including
 * unused codes beyond the stock five bolts. */
#define EF_FIELD(member) offsetof(struct EffectT, ef.member)
_Static_assert (EF_FIELD(Xbow.vel) + 8 * sizeof(vec3_t) <= sizeof(struct EffectT) &&
		EF_FIELD(Xbow.origin) + 8 * sizeof(vec3_t) <= sizeof(struct EffectT),
		"VM_EffectWrite bolt offsets");
static const pr_effect_fields_t pr_effect_fields = {
	EF_FIELD(Chain.owner), EF_FIELD(Chain.material), EF_FIELD(Chain.state),
	EF_FIELD(Xbow.activebolts), EF_FIELD(Xbow.turnedbolts), EF_FIELD(Xbow.vel),
	EF_FIELD(Xbow.origin), EF_FIELD(Missile.angle), EF_FIELD(Missile.origin)
};
#undef EF_FIELD

static void PF_updateeffect (void)
{
	int idx = PF_EffectSlot (G_FLOAT(OFS_PARM0), G_VECTOR(OFS_PARM1), false);
	int type, step, op;
	pr_effect_value_t value;
	if (idx < 0)
		return;
	type = sv.Effects[idx].type;
	MSG_WriteByte (&sv.multicast, svc_update_effect);
	MSG_WriteByte (&sv.multicast, idx);
	MSG_WriteByte (&sv.multicast, type);
	for (step = 0; ; step++)
	{
		op = VM_EffectWrite (&pr_effect_fields, &sv.Effects[idx], type,
				     G_VECTOR(OFS_PARM2), step, &value);
		if (op == EF_DONE)
			break;
		switch (op)
		{
		case EF_BYTE: MSG_WriteByte (&sv.multicast, value.octet); break;
		case EF_ENTITY: MSG_WriteShort (&sv.multicast, G_EDICTNUM(OFS_PARM2)); break;
		case EF_ANGLE: MSG_WriteAngle (&sv.multicast, value.scalar); break;
		case EF_COORD: MSG_WriteCoord (&sv.multicast, value.scalar); break;
		case EF_POSITION: PF_EffectCoords (value.position); break;
		}
	}
	SV_MulticastSpecific (sv.Effects[idx].client_list, true);
}
#endif /* H2W */
#endif /* class and effect builtins */

#if 0	/* not used */
static void PF_randomrange(void)
{
	float num, minv, maxv;

	minv = G_FLOAT(OFS_PARM0);
	maxv = G_FLOAT(OFS_PARM1);

	num = rand() * (1.0 / RAND_MAX);

	G_FLOAT(OFS_RETURN) = ((maxv-minv) * num) + minv;
}

static void PF_randomvalue(void)
{
	float num,range;

	range = G_FLOAT(OFS_PARM0);

	num = rand() * (1.0 / RAND_MAX);

	G_FLOAT(OFS_RETURN) = range * num;
}

static void PF_randomvrange(void)
{
	float num, *minv, *maxv;
	vec3_t result;

	minv = G_VECTOR(OFS_PARM0);
	maxv = G_VECTOR(OFS_PARM1);

	num = rand() * (1.0 / RAND_MAX);
	result[0] = ((maxv[0] - minv[0]) * num) + minv[0];
	num = rand() * (1.0 / RAND_MAX);
	result[1] = ((maxv[1] - minv[1]) * num) + minv[1];
	num = rand() * (1.0 / RAND_MAX);
	result[2] = ((maxv[2] - minv[2]) * num) + minv[2];

	VectorCopy (result, G_VECTOR(OFS_RETURN));
}

static void PF_randomvvalue(void)
{
	float num, *range;
	vec3_t result;

	range = G_VECTOR(OFS_PARM0);

	num = rand() * (1.0 / RAND_MAX);
	result[0] = range[0] * num;
	num = rand() * (1.0 / RAND_MAX);
	result[1] = range[1] * num;
	num = rand() * (1.0 / RAND_MAX);
	result[2] = range[2] * num;

	VectorCopy (result, G_VECTOR(OFS_RETURN));
}
#endif	/* not used */

static void PF_concatv(void)
{
#ifdef PR_EXEC_LIVE
	VM_ConcatV (G_VECTOR(OFS_RETURN), G_VECTOR(OFS_PARM0), G_VECTOR(OFS_PARM1));
#else
	float *in,*range;
	vec3_t result;

	in = G_VECTOR(OFS_PARM0);
	range = G_VECTOR(OFS_PARM1);

	VectorCopy (in, result);
	if (result[0] < -range[0])
		result[0] = -range[0];
	if (result[0] > range[0])
		result[0] = range[0];
	if (result[1] < -range[1])
		result[1] = -range[1];
	if (result[1] > range[1])
		result[1] = range[1];
	if (result[2] < -range[2])
		result[2] = -range[2];
	if (result[2] > range[2])
		result[2] = range[2];

	VectorCopy (result, G_VECTOR(OFS_RETURN));
#endif
}

static void PF_GetString(void)
{
	int idx = (int) G_FLOAT(OFS_PARM0);
#ifndef H2W
	string_t quake;

	if (PR_QuakeMapString (idx, &quake))
	{
		G_INT(OFS_RETURN) = quake;
		return;
	}
#endif

	if (idx < 1 || idx > host_string_count)
	{
		PR_RunError ("%s: unexpected index %d (host_string_count: %d)",
					__thisfunc__, idx, host_string_count);
	}

	G_INT(OFS_RETURN) = PR_SetEngineString(Host_GetString(idx - 1));
}


static void PF_v_factor(void)
// returns (v_right * factor_x) + (v_forward * factor_y) + (v_up * factor_z)
{
#ifdef PR_EXEC_LIVE
	VM_Factor (G_VECTOR(OFS_RETURN), G_VECTOR(OFS_PARM0), NULL, NULL,
		   *sv_globals.v_right, *sv_globals.v_forward, *sv_globals.v_up);
#else
	float *range;
	vec3_t result;

	range = G_VECTOR(OFS_PARM0);

	result[0] = ((*sv_globals.v_right)[0] * range[0]) +
		    ((*sv_globals.v_forward)[0] * range[1]) +
		    ((*sv_globals.v_up)[0] * range[2]);

	result[1] = ((*sv_globals.v_right)[1] * range[0]) +
		    ((*sv_globals.v_forward)[1] * range[1]) +
		    ((*sv_globals.v_up)[1] * range[2]);

	result[2] = ((*sv_globals.v_right)[2] * range[0]) +
		    ((*sv_globals.v_forward)[2] * range[1]) +
		    ((*sv_globals.v_up)[2] * range[2]);

	VectorCopy (result, G_VECTOR(OFS_RETURN));
#endif
}

static void PF_v_factorrange(void)
// returns (v_right * factor_x) + (v_forward * factor_y) + (v_up * factor_z)
{
#ifdef PR_EXEC_LIVE
	vec3_t draws;
	draws[0] = PR_RandomFloat ();
	draws[1] = PR_RandomFloat ();
	draws[2] = PR_RandomFloat ();
	VM_Factor (G_VECTOR(OFS_RETURN), G_VECTOR(OFS_PARM0), G_VECTOR(OFS_PARM1), draws,
		   *sv_globals.v_right, *sv_globals.v_forward, *sv_globals.v_up);
#else
	float num, *minv, *maxv;
	vec3_t result, r2;

	minv = G_VECTOR(OFS_PARM0);
	maxv = G_VECTOR(OFS_PARM1);

	num = PR_RandomFloat ();
	result[0] = ((maxv[0] - minv[0]) * num) + minv[0];
	num = PR_RandomFloat ();
	result[1] = ((maxv[1] - minv[1]) * num) + minv[1];
	num = PR_RandomFloat ();
	result[2] = ((maxv[2] - minv[2]) * num) + minv[2];

	r2[0] = ((*sv_globals.v_right)[0] * result[0]) +
		((*sv_globals.v_forward)[0] * result[1]) +
		((*sv_globals.v_up)[0] * result[2]);

	r2[1] = ((*sv_globals.v_right)[1] * result[0]) +
		((*sv_globals.v_forward)[1] * result[1]) +
		((*sv_globals.v_up)[1] * result[2]);

	r2[2] = ((*sv_globals.v_right)[2] * result[0]) +
		((*sv_globals.v_forward)[2] * result[1]) +
		((*sv_globals.v_up)[2] * result[2]);

	VectorCopy (r2, G_VECTOR(OFS_RETURN));
#endif
}

#if !defined(H2W)
static void PF_matchAngleToSlope(void)
{
	edict_t	*actor;
	vec3_t v_forward, old_forward, old_right, new_angles2 = { 0, 0, 0 };
#ifdef PR_EXEC_LIVE
	float pitch;
#else
	float pitch, mod, dot;
#endif

	// OFS_PARM0 is used by PF_vectoangles below
	actor = G_EDICT(OFS_PARM1);

	AngleVectors(actor->v.angles, old_forward, old_right, *sv_globals.v_up);

	PF_vectoangles();

	pitch = G_FLOAT(OFS_RETURN) - 90;

	new_angles2[1] = G_FLOAT(OFS_RETURN+1);

	AngleVectors(new_angles2, v_forward, *sv_globals.v_right, *sv_globals.v_up);

#ifdef PR_EXEC_LIVE
	VM_Slope (actor->v.angles, pitch, v_forward, old_forward, old_right);
#else
	mod = DotProduct(v_forward, old_right);

	if (mod < 0)
		mod = 1;
	else
		mod = -1;

	dot = DotProduct(v_forward, old_forward);

	actor->v.angles[0] = dot * pitch;
	actor->v.angles[2] = (1-fabs(dot)) * pitch * mod;
#endif
}

/* Objective and extended inventory builtins (Hexen II), weapon sounds
 * and the existing Rust multieffect and seed calls (HexenWorld). */
#ifdef PR_EXEC_LIVE
extern int VM_UpdateObjective (unsigned idx, unsigned mode, unsigned *low, unsigned *high);

static void PF_updateInfoPlaque (void)
{
	unsigned idx = G_FLOAT(OFS_PARM0);
	unsigned mode = G_FLOAT(OFS_PARM1);
	if (!VM_UpdateObjective (idx, mode, &info_mask, &info_mask2))
		PR_RunError ("%s: bad objective index %u", __thisfunc__, idx);
}
#else
static void PF_updateInfoPlaque (void)
{
/* update the objectives in the mission pack :
 * see trigger_objective() and objective_use()  */
	unsigned int check;
	unsigned int idx, mode;
	unsigned int *use;

	idx = G_FLOAT(OFS_PARM0);
	mode = G_FLOAT(OFS_PARM1);

	/* index to infolist.txt must be >= 0 && < 64 */
	if (idx < 32)
	{
		use = &info_mask;
		check = 1U << idx;
	}
	else if (idx < 64)
	{
		use = &info_mask2;
		idx -= 32U;
		check = 1U << idx;
	}
	else
	{
		PR_RunError ("%s: bad objective index %u", __thisfunc__, idx);
	}

	if ( ((mode & 1 /* FORCE_ON */) &&  (*use & check)) ||
	     ((mode & 2 /* FORCE_OFF */) && !(*use & check)) )
		;
	else
	{
		*use ^= check;
	}
}
#endif

static void PF_doWhiteFlash(void)
{
	/* buddha.hc::buddha_die() */
	MSG_WriteByte (&sv.reliable_datagram, svc_stufftext);
	MSG_WriteString (&sv.reliable_datagram, "wf\n");
}

#else  /* H2W: */

extern void SV_setseed(int seed);
extern float SV_seedrand(void);
extern float SV_GetMultiEffectId(void);
extern void SV_ParseMultiEffect(sizebuf_t *sb);

static void PF_setseed(void)
{
	SV_setseed(G_FLOAT(OFS_PARM0));
}

static void PF_seedrand(void)
{
	G_FLOAT(OFS_RETURN) = SV_seedrand();
}

static void PF_multieffect(void)
{
	SV_ParseMultiEffect(&sv.reliable_datagram);
}

static void PF_getmeid(void)
{
	G_FLOAT(OFS_RETURN) = SV_GetMultiEffectId();
}

static void PF_weapon_sound(void)
{
	edict_t	*entity;
	int	sound_num;
	const char	*sample;

	entity = G_EDICT(OFS_PARM0);
	sample = G_STRING(OFS_PARM1);

#ifdef PR_EXEC_LIVE
	sound_num = VM_EffectPrecache (sample, sv.sound_precache, 1, MAX_SOUNDS);
	if (sound_num < 0)
#else
	for (sound_num = 1; sound_num < MAX_SOUNDS && sv.sound_precache[sound_num]; sound_num++)
	{
		if (!strcmp(sample, sv.sound_precache[sound_num]))
			break;
	}

	if (sound_num == MAX_SOUNDS || !sv.sound_precache[sound_num])
#endif
	{
		Con_Printf ("%s: %s not precached\n", __thisfunc__, sample);
		return;
	}
	entity->v.wpn_sound = sound_num;
}
#endif /* H2W */

#ifndef H2W
/* #107 and #108 still validate the QC call without a renderer. Only the
 * GL client needs a model lookup or the remaining arguments. */
static int PF_EffectModelIndex (void)
{
	const char *name = G_STRING(OFS_PARM0);

	PR_CheckEmptyString (name);
#if !defined(SERVERONLY) && defined(GLQUAKE)
	if (!isDedicated)
	{
#ifdef PR_EXEC_LIVE
		return VM_EffectPrecache (name, sv.model_precache, 0, MAX_MODELS);
#else
		int i;
		for (i = 0; i < MAX_MODELS && sv.model_precache[i]; i++)
			if (!strcmp (sv.model_precache[i], name))
				return i;
#endif
	}
#endif
	return -1;
}

/*
=================
PF_set_extra_flags

set_extra_flags(string model, int flags)
=================
*/
static void PF_set_extra_flags(void)
{
	int		i;

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError("%s: Model Extra Flags can only be changed in spawn functions", __thisfunc__);

	i = PF_EffectModelIndex ();
#if !defined(SERVERONLY) && defined(GLQUAKE)
	if (i >= 0)
		sv.models[i]->ex_flags = (int)G_FLOAT(OFS_PARM1);
#else
	(void)i;
#endif
}

/*
=================
PF_set_fx_color

set_fx_color(string model, float r, float g, float b, float a)
=================
*/
static void PF_set_fx_color(void)
{
	int		i;

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError("%s: Model Effect Color can only be set in spawn functions", __thisfunc__);

	i = PF_EffectModelIndex ();
#if !defined(SERVERONLY) && defined(GLQUAKE)
	if (i >= 0)
	{
		sv.models[i]->glow_settings[COLOR_R] = G_FLOAT(OFS_PARM1);
		sv.models[i]->glow_settings[COLOR_G] = G_FLOAT(OFS_PARM2);
		sv.models[i]->glow_settings[COLOR_B] = G_FLOAT(OFS_PARM3);
		sv.models[i]->glow_settings[COLOR_A] = G_FLOAT(OFS_PARM4);
	}
#else
	(void)i;
#endif
}

/*
=================
PF_strhash

float(string s) strhash
=================
*/
#ifdef PR_EXEC_LIVE
extern float VM_StrHash (const char *text);
extern int VM_RegisterExItem (void *items, size_t stride, size_t id_offset,
			      int capacity, int *count, float item);

static void PF_strhash(void)
{
	const char *s = G_STRING(OFS_PARM0);
	PR_CheckEmptyString (s);
	G_FLOAT(OFS_RETURN) = VM_StrHash (s);
}
#else
static void PF_strhash(void)
{
	const char	*s;
	unsigned long hash = 5381;
	int c;

	s = G_STRING(OFS_PARM0);
	PR_CheckEmptyString(s);

	//djb2
	while ((c = *s++))
		hash = ((hash << 5) + hash) + c;	/* hash * 33 + c */

	G_FLOAT(OFS_RETURN) = (float)hash;
}
#endif

/* Extended inventory (protocol 21).  Hexen II only: HexenWorld has no
 * sv.ex_items, no client_t::ex_inventory, and its own builtin numbering --
 * see the H2W arm of pr_builtin[] below, which never names these. */
static void PF_register_ex_item(void)
{
	const char	*item_img;
	float item_id;
	int i;

	if (sv.state != ss_loading && !ignore_precache)
		PR_RunError("%s: Extended Inventory Items can only be registered in spawn functions", __thisfunc__);

	item_img = G_STRING(OFS_PARM0);
	item_id = G_FLOAT(OFS_PARM1);
	PR_CheckEmptyString(item_img);

#ifdef PR_EXEC_LIVE
	i = VM_RegisterExItem (sv.ex_items, sizeof(ex_item_t), offsetof(ex_item_t, id),
			       MAX_ITEMS_EX, &sv.num_ex_items, item_id);
	if (i >= 0)
		q_strlcpy (sv.ex_items[i].icon, item_img, MAX_QPATH);
#else
	for (i = 0; i < MAX_ITEMS_EX; i++)
	{
		if (sv.ex_items[i].id != 0)
		{
			if (sv.ex_items[i].id == (int)item_id)
			{
				q_strlcpy(sv.ex_items[i].icon, item_img, MAX_QPATH);
				break;
			}
		}
		else
		{
			sv.ex_items[i].id = (int)item_id;
			q_strlcpy(sv.ex_items[i].icon, item_img, MAX_QPATH);
			sv.num_ex_items += 1;
			break;
		}
	}
#endif

	//PR_RunError("%s: overflow", __thisfunc__);
}

static void PF_update_ex_item(void)
{
	edict_t	*ent;
	client_t	*client;
	int i;

	float item_id;
	float item_count;
	float result = 0.0f;

	ent = G_EDICT(OFS_PARM0);
	item_id = G_FLOAT(OFS_PARM1);
	item_count = G_FLOAT(OFS_PARM2);

#ifdef PR_EXEC_LIVE
	i = VM_ClientIndex (NUM_FOR_EDICT(ent), svs.maxclients);
	if (i < 0)
		PR_RunError("Entity is not a client");
	client = &svs.clients[i];
#else
	i = NUM_FOR_EDICT(ent);
	if (i < 1 || i > svs.maxclients)
		PR_RunError("Entity is not a client");

	client = svs.clients + (i - 1);
#endif
	result = INV_UpdateExItem(client->ex_inventory, item_id, item_count, true);

	G_FLOAT(OFS_RETURN) = result;
	//PR_RunError("%s: overflow", __thisfunc__);
}
#endif	/* !H2W */
/* End of objective and extended inventory builtins. */



#ifndef H2W
/*
===============================================================================

	THE 2021 QUAKE RERELEASE'S BUILTINS (#1291)

Ironwail d5979e28, pr_cmds.c "2021 re-release" (PF_finalefinished,
PF_CheckPlayerEXFlags, PF_walkpathtogoal, PF_localsound) and pr_builtindefs,
pr_edict.c PR_InitBuiltins.  Quake's progs alone reach them: Hexen II's
numbers stop at #130, and PR_BindQuakeBuiltins points only a Quake image's
calls past it.

===============================================================================
*/

/* A Hexen II progs that calls past #130 meets PF_Fixme's error, as before. */
static qboolean PF_QuakeOnly (void)
{
	if (PF_QuakeProgs ())
		return true;
	PR_RunError ("unimplemented builtin");
	return false;
}

/* float() finaleFinished: the rerelease's ending asks whether its own
 * finale screen is done.  Ironwail answers 0, and so does this. */
static void PF_finaleFinished (void)
{
	if (PF_QuakeOnly ())
		G_FLOAT(OFS_RETURN) = 0;
}

/* float(entity player) CheckPlayerEXFlags: the rerelease client's player
 * settings (weapon swap order).  None here; Ironwail answers 0 too. */
static void PF_CheckPlayerEXFlags (void)
{
	if (PF_QuakeOnly ())
		G_FLOAT(OFS_RETURN) = 0;
}

/* float(string s) stof, the rerelease's #81: HexenWorld's #101. */
static void PF_QuakeStof (void)
{
	if (PF_QuakeOnly ())
		PF_stof ();
}

/* float(float dist, vector goal) walkpathtogoal: path monsters along the
 * rerelease's nav nodes.  0 is PATH_ERROR, on which ai_pathtogoal falls
 * back to movetogoal, Quake's own chase; Ironwail answers the same. */
static void PF_walkpathtogoal (void)
{
	if (PF_QuakeOnly ())
		G_FLOAT(OFS_RETURN) = 0;
}

/* void(entity client, string sample) localsound: a sound only that client
 * hears.  Ironwail sends svc_localsound, which Hexen II's protocol lacks;
 * the client's own `play' (snd_dma.c S_Play) is the same thing -- a local,
 * unspatialised sound -- and every Hexen II client has it.  As Ironwail,
 * the sample must be precached; PR_SoundToPlay picks the copy sound()
 * would, so in the cross modes a Quake sample plays as its "quake:" name.
 * The name is quoted, because the console splits a word at ':', and must
 * hold nothing that could end the quotes or the command. */
static void PF_localsound (void)
{
#ifdef PR_EXEC_LIVE
	const char *sample, *name;
#else
	const char	*sample, *name, *c;
#endif
	client_t	*client;
	int		entnum;

	if (!PF_QuakeOnly ())
		return;
	entnum = G_EDICTNUM(OFS_PARM0);
	sample = G_STRING(OFS_PARM1);
	if (entnum < 1 || entnum > SV_MAXCLIENTS)
	{
		Con_Printf ("tried to localsound to a non-client\n");
		return;
	}
#ifdef PR_EXEC_LIVE
	if (!VM_LocalSample (sample))
	{
		Con_Printf ("SV_LocalSound: %s is not a sound name\n", sample);
		return;
	}
#else
	for (c = sample; *c; c++)
	{
		if (!(q_isalnum (*c) || *c == '_' || *c == '-' || *c == '.' || *c == '/'))
		{
			Con_Printf ("SV_LocalSound: %s is not a sound name\n", sample);
			return;
		}
	}
#endif
	name = PR_SoundToPlay (sample);
	if (!sample[0] || !PR_SoundPrecached (name))
	{
		Con_Printf ("SV_LocalSound: %s not precached\n", sample);
		return;
	}
	client = &svs.clients[entnum - 1];
	if (!client->active)
		return;
	MSG_WriteByte (&SV_NETMSG(client), svc_stufftext);
	MSG_WriteString (&SV_NETMSG(client), va("play \"%s\"\n", name));
}

/* What a Quake image's builtin #0 functions are bound to by name, and its
 * numbered ones whose number means something else in Hexen II's table.
 * Ironwail binds a #0 function by its name (pr_edict.c PR_InitBuiltins);
 * the rerelease's update 3 declares bprint, sprint, centerprint,
 * finaleFinished, localsound, CheckPlayerEXFlags and walkpathtogoal so.
 * Its first release numbered finaleFinished #79 and localsound #80, and it
 * calls stof #81 and checkextension #99: Hexen II's plaque_draw, rain_go,
 * particleexplosion and matchAngleToSlope.  ex_draw_* and ex_bot_* stay
 * unbound, as in Ironwail: debug drawing and the rerelease's bots. */
static const struct
{
	const char	*name;		/* a #0 function's name, or NULL */
	int		number;		/* a numbered call to move, or 0 */
	builtin_t	func;
} pr_quake_rerelease[] =
{
	{ "ex_centerprint",		0,	PF_centerprint },
	{ "ex_bprint",			0,	PF_bprint },
	{ "ex_sprint",			0,	PF_sprint },
	{ "ex_finalefinished",		0,	PF_finaleFinished },
	{ "ex_CheckPlayerEXFlags",	0,	PF_CheckPlayerEXFlags },
	{ "ex_walkpathtogoal",		0,	PF_walkpathtogoal },
	{ "ex_localsound",		0,	PF_localsound },
	{ "finaleFinished",		79,	PF_finaleFinished },
	{ "localsound",			80,	PF_localsound },
	{ "stof",			81,	PF_QuakeStof },
	{ "checkextension",		99,	PF_checkextension },
};
#endif	/* !H2W */

static builtin_t pr_builtin[] =
{
	PF_Fixme,

	PF_makevectors,		// void(entity e) makevectors		= #1
	PF_setorigin,		// void(entity e, vector o) setorigin	= #2
	PF_setmodel,		// void(entity e, string m) setmodel	= #3
	PF_setsize,		// void(entity e, vector min, vector max) setsize	= #4
	PF_lightstylestatic,	// 5

	PF_break,		// void() break				= #6
	PF_random,		// float() random			= #7
	PF_sound,		// void(entity e, float chan, string samp) sound	= #8
	PF_normalize,		// vector(vector v) normalize		= #9
	PF_error,		// void(string e) error			= #10
	PF_objerror,		// void(string e) objerror		= #11
	PF_vlen,		// float(vector v) vlen			= #12
	PF_vectoyaw,		// float(vector v) vectoyaw		= #13
	PF_Spawn,		// entity() spawn			= #14
	PF_Remove,		// void(entity e) remove		= #15
	PF_traceline,		// float(vector v1, vector v2, float tryents) traceline	= #16
	PF_checkclient,		// entity() clientlist			= #17
	PF_Find,		// entity(entity start, .string fld, string match) find	= #18
	PF_precache_sound,	// void(string s) precache_sound	= #19
	PF_precache_model,	// void(string s) precache_model	= #20
	PF_stuffcmd,		// void(entity client, string s)stuffcmd	= #21
	PF_findradius,		// entity(vector org, float rad) findradius	= #22
	PF_bprint,		// void(string s) bprint		= #23
	PF_sprint,		// void(entity client, string s) sprint	= #24
	PF_dprint,		// void(string s) dprint		= #25
	PF_ftos,		// void(string s) ftos			= #26
	PF_vtos,		// void(string s) vtos			= #27
	PF_coredump,		// PF_coredump	= #28
	PF_traceon,		// PF_traceon	= #29
	PF_traceoff,		// PF_traceoff	= #30
	PF_eprint,		// void(entity e) debug print an entire entity	= #31
	PF_walkmove,		// float(float yaw, float dist) walkmove	= #32
	PF_tracearea,		// float(vector v1, vector v2, vector mins, vector maxs, 
				//		float tryents) traceline	= #33
	PF_droptofloor,		// PF_droptofloor = #34
	PF_lightstyle,		// 35
	PF_rint,		// 36
	PF_floor,		// 37
	PF_ceil,		// 38
	PF_Fixme,
	PF_checkbottom,		// 40
	PF_pointcontents,	// 41
	PF_particle2,
	PF_fabs,		// 43
	PF_aim,			// 44
	PF_cvar,		// 45
	PF_localcmd,		// 46
	PF_nextent,		// 47
	PF_particle,		// 48
	PF_changeyaw,		// 49
	PF_vhlen,		// float(vector v) vhlen		= #50
	PF_vectoangles,		// 51

	PF_WriteByte,		// 52
	PF_WriteChar,		// 53
	PF_WriteShort,		// 54
	PF_WriteLong,		// 55
	PF_WriteCoord,		// 56
	PF_WriteAngle,		// 57
	PF_WriteString,		// 58
	PF_WriteEntity,		// 59

	PF_dprintf,		// void(string s1, string s2) dprint	= #60
	PF_Cos,			// 61
	PF_Sin,			// 62
	PF_AdvanceFrame,	// 63
	PF_dprintv,		// void(string s1, string s2) dprint	= #64
	PF_RewindFrame,		// 65
	PF_setclass,

#ifdef H2W
	SV_MoveToGoal,
#else
	PF_movetogoal,		// 67
#endif
	PF_precache_file,
	PF_makestatic,

	PF_changelevel,

	PF_lightstylevalue,	// 71

	PF_cvar_set,
	PF_centerprint,

	PF_ambientsound,

	PF_precache_model2,
	PF_precache_sound2,	// precache_sound2 is different only for qcc
	PF_precache_file,

	PF_setspawnparms,
	PF_plaque_draw,
	PF_rain_go,		// 80
	PF_particleexplosion,	// 81
	PF_movestep,
	PF_advanceweaponframe,
	PF_sqrt,

	PF_particle3,		// 85
	PF_particle4,		// 86
	PF_setpuzzlemodel,	// 87

	PF_starteffect,		// 88
	PF_endeffect,		// 89

	PF_precache_puzzle_model,	// 90
	PF_concatv,		// 91
	PF_GetString,		// 92
	PF_SpawnTemp,		// 93
	PF_v_factor,		// 94
	PF_v_factorrange,	// 95

	PF_precache_sound3,	// 96
	PF_precache_model3,	// 97
	PF_precache_file,	// 98
#if !defined(H2W)
	PF_matchAngleToSlope,	// 99
	PF_updateInfoPlaque,	// 100

	PF_precache_sound4,	// 101
	PF_precache_model4,	// 102
	PF_precache_file,	// 103

	PF_doWhiteFlash,	// 104
	PF_UpdateSoundPos,	// 105
	PF_StopSound,		// 106

#ifdef QUAKE2
	PF_Fixme,		// 107
	PF_Fixme,		// 108
	PF_Fixme,		// 109
	PF_Fixme,		// 110
	PF_pimpmodel,		// 111
	PF_sin,			// 112
	PF_cos,			// 113
	PF_sqrt,		// 114
	PF_changepitch,		// 115
	PF_TraceToss,		// 116
	PF_etos,		// 117
	PF_WaterMove,		// 118
	/* 119-129 reserved: the Hexenwail extension range starts at #130.
	 * uhexen2-a5nn.35 */
	PF_Fixme,		// 119
	PF_Fixme,		// 120
	PF_Fixme,		// 121
	PF_Fixme,		// 122
	PF_Fixme,		// 123
	PF_Fixme,		// 124
	PF_Fixme,		// 125
	PF_Fixme,		// 126
	PF_Fixme,		// 127
	PF_Fixme,		// 128
	PF_Fixme,		// 129
#else
	PF_set_extra_flags,	// void(string model, int flags) set_extra_flags	= #107
	PF_set_fx_color,	// void(string model, float r, float g, float b, float a) set_fx_color	= #108
	PF_strhash,		// float(string s1) strhash = #109
	PF_register_ex_item,	// void (string img, float id)	= #110
	PF_pimpmodel,		// float(entity e, vector glow_color) pimpmodel = #111
	PF_update_ex_item,	// float (entity forent, float id, float amount)	= #112
	PF_Fixme,		// 113
	/* 114-129 reserved: the Hexenwail extension range starts at #130.
	 * uhexen2-a5nn.35 */
	PF_Fixme,		// 114
	PF_Fixme,		// 115
	PF_Fixme,		// 116
	PF_Fixme,		// 117
	PF_Fixme,		// 118
	PF_Fixme,		// 119
	PF_Fixme,		// 120
	PF_Fixme,		// 121
	PF_Fixme,		// 122
	PF_Fixme,		// 123
	PF_Fixme,		// 124
	PF_Fixme,		// 125
	PF_Fixme,		// 126
	PF_Fixme,		// 127
	PF_Fixme,		// 128
	PF_Fixme,		// 129
#endif

#else  /* H2W: */
	PF_logfrag,		// 99

	PF_infokey,		// 100
	PF_stof,		// 101
	PF_multicast,		// 102
	PF_turneffect,		// 103
	PF_updateeffect,	// 104
	PF_setseed,		// 105
	PF_seedrand,		// 106
	PF_multieffect,		// 107
	PF_getmeid,		// 108
	PF_weapon_sound,	// 109
	PF_bcenterprint2,	// 110
	PF_print_indexed,	// 111
	PF_centerprint,		// 112: same varargs and wire format as #73
	PF_name_print,		// 113
	PF_StopSound,		// 114
	PF_UpdateSoundPos,	// 115

	PF_precache_sound,	// 116
	PF_precache_model,	// 117
	PF_precache_file,	// 118
	PF_setsiegeteam,	// 119
	PF_updateSiegeInfo,	// 120
	/* 121-129 reserved: the Hexenwail extension range starts at #130.
	 * uhexen2-a5nn.35 */
	PF_Fixme,		// 121
	PF_Fixme,		// 122
	PF_Fixme,		// 123
	PF_Fixme,		// 124
	PF_Fixme,		// 125
	PF_Fixme,		// 126
	PF_Fixme,		// 127
	PF_Fixme,		// 128
	PF_Fixme,		// 129
#endif /* H2W */

	/* Common to every build, which is the whole point of the number.
	 * uhexen2-a5nn.35 */
	PF_checkextension,	// 130

#ifndef H2W
	/* the 2021 Quake rerelease's, for Quake's progs alone (#1291) */
	PF_finaleFinished,	// 131
	PF_CheckPlayerEXFlags,	// 132
	PF_walkpathtogoal,	// 133
	PF_localsound,		// 134
	PF_QuakeStof,		// 135
#endif
};

const builtin_t *pr_builtins = pr_builtin;
int pr_numbuiltins = sizeof(pr_builtin) / sizeof(pr_builtin[0]);

#ifdef PR_EXEC_LIVE
/* Only these two operations may stay in a poll: they cannot reenter,
 * retain words or throw. Never infer a binding from a mod's slot number.
 * Linked Quake images use the hook path (rounding depends on the caller). */
const vm_leaf *VM_MathLeaves (void)
{
	static const vm_leaf leaves[sizeof(pr_builtin) / sizeof(pr_builtin[0])] = {
		[36] = PR_RoundWords, [43] = PR_FabsWords
	};
	if (pr_builtins != pr_builtin || pr_builtin[36] != PF_rint || pr_builtin[43] != PF_fabs)
		return NULL;
	return leaves;
}
#endif

#ifndef H2W
/* The slot in pr_builtin[] that holds `func', or 0 (PF_Fixme). */
static int PR_BuiltinNumber (builtin_t func)
{
	int	i;

	for (i = 1; i < pr_numbuiltins; i++)
	{
		if (pr_builtin[i] == func)
			return i;
	}
	return 0;
}

/* The pr_quake_rerelease entry a Quake function binds to, or -1: a #0
 * function (no statements, parameters or locals, as Ironwail tests) by its
 * name, a numbered one by the number it calls.  The name is matched without
 * case: Ironwail spells ex_finalefinished in lower case while the
 * rerelease's defs.qc declares ex_finaleFinished, and a progs compiled
 * either way must bind.  Pure over its arguments, so
 * test_quake_rerelease_builtins.py compiles it. */
int PR_QuakeRereleaseEntry (int first_statement, int parm_start, int locals,
			    const char *name)
{
#ifdef PR_EXEC_LIVE
	return VM_QuakeEntry (first_statement, parm_start, locals, name, pr_quake_rerelease,
			      sizeof(pr_quake_rerelease) / sizeof(*pr_quake_rerelease));
#else
	size_t	i;

	for (i = 0; i < sizeof(pr_quake_rerelease) / sizeof(pr_quake_rerelease[0]); i++)
	{
		if (first_statement == 0 && !parm_start && !locals && name &&
		    pr_quake_rerelease[i].name && !q_strcasecmp (name, pr_quake_rerelease[i].name))
			return (int) i;
		if (first_statement < 0 && pr_quake_rerelease[i].number &&
		    -first_statement == pr_quake_rerelease[i].number)
			return (int) i;
	}
	return -1;
#endif
}

/* Called by PR_BindQuakeABI while the Quake image is the current one, so its
 * functions and strings are still its own: point every rerelease call at
 * the Hexen II slot that does what the rerelease means. */
void PR_BindQuakeBuiltins (void)
{
	int	i, e, bound = 0;

	for (i = 0; i < progs->numfunctions; i++)
	{
		dfunction_t *f = &pr_functions[i];

		e = PR_QuakeRereleaseEntry (f->first_statement, f->parm_start, f->locals,
					    f->first_statement ? NULL : PR_GetString (f->s_name));
		if (e < 0)
			continue;
		f->first_statement = -PR_BuiltinNumber (pr_quake_rerelease[e].func);
		bound++;
	}
	if (bound)
		Con_DPrintf ("Quake progs: %d rerelease builtin(s) bound\n", bound);
}
#endif

#ifndef H2W
/* Mode 2 (#1174): Hexen II's worldspawn owns the map, so Quake's never
 * runs. Precache what it would have: W_Precache, then every literal its
 * worldspawn passes to precache_sound or precache_model. Read from the
 * player's own progs rather than a copied list. Statement operands are
 * already relocated into the joined image. */
void PR_QuakePlayerPrecache (func_t worldspawn)
{
#ifdef PR_EXEC_LIVE
	int next = pr_functions[worldspawn].first_statement;
	int slot, arg;
	while ((slot = VM_NextPrecache (progs, pr_statements, pr_functions, pr_globals,
				        pr_numbuiltins, &next, &arg)) != 0)
	{
		builtin_t b = pr_builtin[slot];
		const char *s = PR_GetString (arg);
#else
	const dfunction_t *ws = &pr_functions[worldspawn];
	int i;

	if (ws->first_statement <= 0)
		return;
	for (i = ws->first_statement; i + 1 < progs->numstatements; i++)
	{
		const dstatement_t *store = &pr_statements[i], *call = store + 1;
		const dfunction_t *fn;
		builtin_t b;
		const char *s;

		if (store->op == OP_DONE || store->op == OP_RETURN)
			break;
		/* id's qcc copies every argument with STORE_V. */
		if ((store->op != OP_STORE_S && store->op != OP_STORE_V) ||
		    store->b != OFS_PARM0 || call->op != OP_CALL1)
			continue;
		if ((unsigned)G_INT(call->a) >= (unsigned)progs->numfunctions)
			continue;
		fn = &pr_functions[G_INT(call->a)];
		if (fn->first_statement >= 0 || -fn->first_statement >= pr_numbuiltins)
			continue;
		b = pr_builtin[-fn->first_statement];
		s = PR_GetString (G_INT(store->a));
#endif
		if (b == PF_precache_sound || b == PF_precache_sound2)
			PR_PrecacheSoundSide (s, true);	/* the Quake player's own */
		else if (b == PF_precache_model || b == PF_precache_model2)
			PR_PrecacheModel (s);
	}
}
#endif
