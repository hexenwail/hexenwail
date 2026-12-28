/*
 * cl_main.c -- hexen2 client main loop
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
#include "bgmusic.h"
#include "cdaudio.h"
#include "cl_csqc.h"
#include "cl_muzzle.h"
#include "cl_hw.h"
#include "texteff.h"	/* TextEff_BloodReset (#808) */
#include "quake_effects.h"

#if defined(H2W_INTEGRATED)
extern int CL_TryFallback (int force);
static qboolean CL_AutoProtocolFallback (qboolean force)
{
	int result = CL_TryFallback (force);
	if (result < 0)
		Host_Propagate (1);
	return result > 0;
}
#endif

extern cvar_t r_dlight_profiles;

client_state_t	cl;
/* The host clears this opaque, renderer-specific record after a level. */
byte *const cl_state_bytes = (byte *)&cl;
const size_t cl_state_size = sizeof(cl);
#include "cl_input_fields.inc"
// FIXME: put these on hunk?
efrag_t		cl_efrags[MAX_EFRAGS];
entity_t	cl_entities[MAX_EDICTS];
entity_t	cl_static_entities[MAX_STATIC_ENTITIES];
lightstyle_t	cl_lightstyle[MAX_LIGHTSTYLES];
const double *const r_lightstyle_time = &cl.time;	/* client clock for R_AnimateLight */
dlight_t	cl_dlights[MAX_DLIGHTS];

int		cl_numvisedicts;

entity_t	*cl_visedicts[MAX_VISEDICTS];

#include "cl_entities.h"

/* cl_inlude.rs publishes all fields before either callback can abort the frame. */
enum { INTERMISSION_READY, INTERMISSION_LOAD_STRINGS, INTERMISSION_BAD_NUMBER };
extern int h2_setup_intermission (int, int, double, double, int *, int *, int *,
				   int *, const char **, int *, int *);

void CL_SetupIntermission (int num)
{
	switch (h2_setup_intermission (num, oem.integer, cl.time, realtime,
		&cl.intermission, &cl.completed_time, &cl.message_index, &cl.intermission_flags,
		&cl.intermission_pic, &cl.lasting_time, &cl.intermission_next))
	{
	case INTERMISSION_LOAD_STRINGS:
		Host_LoadStrings ();
		break;
	case INTERMISSION_BAD_NUMBER:
		Host_Error ("%s: Bad intermission number %d", __thisfunc__, cl.intermission);
	}
}

typedef struct { void *data; size_t size; } cl_reset_region_t;
const struct {
	const qboolean *active;
	cl_reset_region_t client;
	entity_t *statics;
	const int *count;
	size_t stride;
	sizebuf_t *message;
	cl_reset_region_t frags, entities, lights, styles;
	efrag_t **free;
	byte *frame, *sequence, *reference, *last, *last_sequence, *build;
} CL_ResetFields = {
	&sv.active, { &cl, sizeof(cl) }, cl_static_entities, &cl.num_statics, sizeof(entity_t), &cls.message,
	{ cl_efrags, sizeof(cl_efrags) }, { cl_entities, sizeof(cl_entities) },
	{ cl_dlights, sizeof(cl_dlights) }, { cl_lightstyle, sizeof(cl_lightstyle) },
	&cl.free_efrags, &cl.current_frame, &cl.current_sequence, &cl.reference_frame,
	&cl.last_frame, &cl.last_sequence, &cl.need_build
};

_Static_assert(key_message == 2 && clc_disconnect == 2, "disconnect constants");
byte *const cl_shifts = (byte *)cl.cshifts;
const size_t cl_shift_bytes = sizeof(cl.cshifts);
int *const cl_intermission = &cl.intermission;

/* Finalization may abort the host frame; keep it outside the Rust call. */
extern int CL_QueueSignon (int statics);
void CL_SignonReply (void)
{
	if (CL_QueueSignon (cl.num_statics))
	{
		SCR_EndLoadingPlaque ();	// allow normal screen updates
		CL_LoadCSProgs ();
	}
}

const struct {
	const cl_entity_layout_t *layout;
	entity_t *entities;
	const int *count, *view;
	const vec3_t *angles, *eye;
	const double *time;
	qmodel_t *const *world;
	size_t frame, name, hulls;
} CL_Diagnostics = {
	&cl_entity_layout, cl_entities, &cl.num_entities, &cl.viewentity,
	&cl.viewangles, &r_refdef.vieworg, &cl.time, &cl.worldmodel,
	offsetof(entity_t, frame), offsetof(qmodel_t, name), offsetof(qmodel_t, hulls)
};

extern void CL_UpdateDevStats (void);

/*
===============
CL_ReadFromServer

Read all incoming data from the server
===============
*/
int CL_ReadFromServer (void)
{
#if defined(H2W_INTEGRATED)
	HWCL_Frame ();
	if (HWCL_Active ())
	{
		CL_Muzzle_HWAck (HWCL_IncomingAcknowledged ());
		/* HexenWorld owns its socket and netchan; do not ask the Hexen II
		 * qsocket layer to read a null cls.netcon.  Its retained snapshots
		 * feed the maintained renderer through the same relink path as H2. */
		CL_AdvanceTime ();
		HWCL_ApplyState ();
		CL_RelinkEntities ();
		HWCL_LinkPackedProjectiles ();
		CL_UpdateEffects ();
		CL_Muzzle_ApplyEffects ();	/* idle unless cl_muzzle_hw slid one */
		CL_UpdateTEnts ();
		HWCL_UpdateTempEntities ();
		CL_UpdateDevStats ();
		return 0;
	}
	/* Only a live network game needs a qsocket.  Demo playback has none --
	 * CL_GetMessage reads cls.demofh -- so gating on cls.netcon alone froze
	 * every demo at the loading plaque until "load timeout".  That is the
	 * whole menu for mods that drive their front end from startdemos (Storm
	 * of the Thyrion, Shadows of Chaos), so it read as "mod loading broken".
	 * GitHub #209. */
	if (!cls.netcon && !cls.demoplayback)
		return 0;
#endif

	if (CL_DrainMessages () == -1)
	{
#if defined(H2W_INTEGRATED)
		if (CL_AutoProtocolFallback (true))
			return 0;
#endif
		Host_Error ("%s: lost server connection", __thisfunc__);
	}
#if defined(H2W_INTEGRATED)
	if (CL_AutoProtocolFallback (false))
		return 0;
#endif
	if (cl_shownet.integer)
		Con_Printf ("\n");

	CL_RelinkEntities ();
	CL_UpdateEffects ();
	CL_Muzzle_ApplyEffects ();
	CL_UpdateTEnts ();

	CL_UpdateDevStats ();

// bring the links up to date
	return 0;
}

/*
=================
CL_TestFixtureAllowed

The gate on testparticles (r_part.c) and testentity, which put fixed content
in front of the camera for the GL-against-SDL_GPU sweeps (#340 P3b,
tools/sweep-particles-gpu.steps): every effect in the game spawns from rand ()
and the frame time, so no two runs see the same particles.  Cheat-gated on
noclip's conditions (no deathmatch, no coop, skill 2 or under) plus a server
in this process, since both commands act on the local client alone.
=================
*/
qboolean CL_TestFixtureAllowed (void)
{
	if (cls.state != ca_connected || !cl.worldmodel || !sv.active ||
	    *sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
	{
		Con_Printf ("%s: single player only, skill 2 or under\n", Cmd_Argv (0));
		return false;
	}
	return true;
}

/*
=================
CL_TestEntity_f

`testentity <model> <x> <y> <z> [<pitch> <yaw> <roll> [<frame> [<drawflags>]]]'
adds a sprite or alias model as a static entity, as a map's makestatic does,
which lasts until the next map.  The particle sweep's sprites are these: an oriented one flush with a
wall is decided by the sprite's polygon offset alone.
=================
*/
void CL_TestEntity_f (void)
{
	entity_t	*ent;
	qmodel_t	*mod;
	fshandle_t	fh;
	byte		id[4];
	unsigned int	ident;
	size_t		n;
	int		i, argc = Cmd_Argc ();

	if (argc != 5 && argc != 8 && argc != 9 && argc != 10)
	{
		Con_Printf ("usage: testentity <model> <x> <y> <z> "
			    "[<pitch> <yaw> <roll> [<frame> [<drawflags>]]]\n");
		return;
	}
	if (!CL_TestFixtureAllowed ())
		return;
	if (cl.num_statics >= MAX_STATIC_ENTITIES)
	{
		Con_Printf ("testentity: too many static entities\n");
		return;
	}
	/* By the file's ident, which is what Mod_LoadModel dispatches on: any
	 * other file loads as a brush model, and a .bsp loaded mid-map renames
	 * the map's own inline models ("*1"..) to its submodels, under every
	 * entity already pointing at them. */
	if (FS_OpenFileHandle (Cmd_Argv (1), &fh, NULL) < 0)
	{
		Con_Printf ("testentity: can't find %s\n", Cmd_Argv (1));
		return;
	}
	n = FS_fread (id, 1, 4, &fh);
	FS_fclose (&fh);
	ident = id[0] | (id[1] << 8) | (id[2] << 16) | ((unsigned int) id[3] << 24);
	if (n != 4 || (ident != IDSPRITEHEADER && ident != IDPOLYHEADER && ident != RAPOLYHEADER))
	{
		Con_Printf ("testentity: %s is not a sprite or an alias model\n", Cmd_Argv (1));
		return;
	}
	mod = Mod_ForName (Cmd_Argv (1), false);
	if (!mod || (mod->type != mod_sprite && mod->type != mod_alias))
	{
		Con_Printf ("testentity: can't load %s\n", Cmd_Argv (1));
		return;
	}

	ent = &cl_static_entities[cl.num_statics++];
	memset (ent, 0, sizeof(*ent));
	ent->model = mod;
	ent->colormap = vid.colormap;
	for (i = 0; i < 3; i++)
	{
		ent->origin[i] = atof (Cmd_Argv (2 + i));
		ent->angles[i] = (argc >= 8) ? atof (Cmd_Argv (5 + i)) : 0.0f;
	}
	if (argc >= 9)
		ent->frame = atoi (Cmd_Argv (8));
	if (argc >= 10)
		ent->drawflags = atoi (Cmd_Argv (9));
	VectorCopy (ent->origin, ent->baseline.origin);
	VectorCopy (ent->angles, ent->baseline.angles);
	ent->baseline.frame = ent->frame;
	ent->baseline.drawflags = ent->drawflags;
	R_AddEfrags (ent);
}
