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

_Static_assert(mod_sprite == 1 && mod_alias == 2 && MAX_STATIC_ENTITIES == 2048, "fixture ABI");
const size_t cl_fixture_model_type = offsetof(qmodel_t, type);
