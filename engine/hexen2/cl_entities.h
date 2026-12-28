/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 * Target layout and renderer callbacks for Rust-owned entity pools. */
#include <stddef.h>
#include "cl_hw.h"
#include "cl_muzzle.h"
#include "quake_effects.h"

extern cvar_t r_dlight_profiles;

_Static_assert(sizeof(scoreboard_t) == 16432, "demo scoreboard ABI");
/* Pair with cl_storage.rs: the embedded view model varies by renderer. */
_Static_assert(offsetof(client_state_t, frames) == sizeof(entity_t) +
               (sizeof(void *) == 8 ? 117956 : _Alignof(double) == 8 ? 105608 : 105600) &&
               sizeof(client_frames2_t) == 655364 && sizeof(struct EffectT) == 340 &&
               MAX_CLIENT_STATES == 8192, "client level storage ABI");
_Static_assert(key_game == 0 && K_MWHEELUP == 203 && K_MWHEELDOWN == 204, "button inputs");
_Static_assert(SIGNONS == 4 && MOVETYPE_FLY == 5, "keyboard movement");
_Static_assert(clc_frame == 6 && clc_move == 3, "movement packet opcodes");
_Static_assert(ca_connected == 2 && sizeof(cactive_t) == sizeof(int), "connection state");
_Static_assert(MAX_EDICTS == 32000 && MAX_EFRAGS == 32768 && MAX_VISEDICTS == 16384,
               "cl_storage pool capacities");
#ifdef GLQUAKE
_Static_assert(sizeof(entity_t) == (sizeof(void *) == 8 ? 400 : _Alignof(double) == 8 ? 376 : 364),
               "cl_storage GL entity stride");
#else
_Static_assert(sizeof(entity_t) == (sizeof(void *) == 8 ? 360 : _Alignof(double) == 8 ? 336 : 324),
               "cl_storage software entity stride");
#endif

typedef struct {
	size_t stride, model, force, baseline, msgtime, msg_origins, origin, msg_angles, angles;
	size_t previousorigin, currentorigin, previousangles, currentangles;
	size_t start, window, lerpflags, finish;
	size_t effects, alpha, drawflags;
} cl_entity_layout_t;
#define CL_OFFSET(field) offsetof(entity_t, field)
static const cl_entity_layout_t cl_entity_layout = {
	sizeof(entity_t), CL_OFFSET(model), CL_OFFSET(forcelink), CL_OFFSET(baseline.flags),
	CL_OFFSET(msgtime), CL_OFFSET(msg_origins), CL_OFFSET(origin), CL_OFFSET(msg_angles),
	CL_OFFSET(angles), CL_OFFSET(previousorigin), CL_OFFSET(currentorigin),
	CL_OFFSET(previousangles), CL_OFFSET(currentangles), CL_OFFSET(movelerpstart),
	CL_OFFSET(movelerptime), CL_OFFSET(lerpflags), CL_OFFSET(lerpfinish),
	CL_OFFSET(effects), CL_OFFSET(alpha), CL_OFFSET(drawflags)
};
#undef CL_OFFSET

_Static_assert(sizeof(qboolean) == 4 && sizeof(efrag_t) == 4 * sizeof(void *) &&
	       offsetof(efrag_t, entnext) == 3 * sizeof(void *) && sizeof(dlight_t) == 52 &&
	       sizeof(lightstyle_t) == 72 && sizeof(model_light_t) == 24 &&
	       MAX_DLIGHTS == 128 && MAX_LIGHTSTYLES == 256 && MAX_STYLESTRING == 64 &&
	       GLOW_SETTINGS_COUNT == 10 && ENTALPHA_ZERO == 1 && DRF_TRANSLUCENT == 128,
	       "cl_entities pool ABI");

#ifdef GLQUAKE
#define CL_RENDERER 0
#elif defined(WEBSOFT)
#define CL_RENDERER 1
#else
#define CL_RENDERER 2
#endif

typedef struct {
	unsigned short hints[4 * MAX_DLIGHTS];
	unsigned int seed;
	int relinks, presented, count;
	dlight_t discard;
} cl_relink_state_t;
static cl_relink_state_t cl_relink_state = { .presented = -1 };

typedef struct {
	cl_relink_state_t *state;
	dlight_t *lights;
	const lightstyle_t *styles;
	const float *eye;
	double time;
} cl_light_pool_t;

typedef struct {
	cl_light_pool_t pool;
	double latest;
	float fraction, flash_intensity;
	int view, step, chase, profiles, dynamic, extra, torch, missile, colored, renderer;
	const cl_entity_layout_t *layout;
	size_t model_type, model_flags, model_profile;
	entity_t **visible;
	int *count, capacity;
} cl_relink_frame_t;

typedef struct {
	int index, effects, quake, darkfield, alias_flash, muzzle, trail_light;
	vec3_t oldorg, forward;
} cl_actor_t;

enum { CL_LINK_END, CL_LINK_REMOVE, CL_LINK_MUZZLE };
extern void h2_cl_present (cl_relink_state_t *, int *);
extern float h2_cl_lerp (double *, double *, int, int);
extern void h2_cl_begin (cl_relink_state_t *, int *, float, vec3_t *, float *, vec3_t *, float *, int, int);
extern int h2_cl_relink (const cl_relink_frame_t *, cl_actor_t *, entity_t *, int);
extern int h2_cl_visuals (const cl_relink_frame_t *, cl_actor_t *, entity_t *, int, int);
extern int h2_cl_submit (const cl_relink_frame_t *, cl_actor_t *, entity_t *, int, const float *, int);
extern void h2_cl_publish (const cl_relink_frame_t *, const cl_actor_t *, entity_t *);
extern void h2_cl_self_light (const cl_light_pool_t *, int, double, int, int, int, const float *, const float *);
extern dlight_t *h2_cl_alloc (const cl_light_pool_t *, int, const cl_entity_layout_t *, entity_t *, int);
extern void h2_cl_decay (dlight_t *, double, float);

static cl_light_pool_t CL_LightPool (void)
{
	cl_light_pool_t pool = { &cl_relink_state, cl_dlights, cl_lightstyle, r_origin, cl.time };
	return pool;
}

void CL_VisEdictsForRender (void)
{
	h2_cl_present (&cl_relink_state, &cl_numvisedicts);
}

dlight_t *CL_AllocDlight (int key)
{
	cl_light_pool_t pool = CL_LightPool ();
	return h2_cl_alloc (&pool, key, &cl_entity_layout, cl_entities, cl.num_entities);
}

void CL_DecayLights (void)
{
	h2_cl_decay (cl_dlights, cl.time, host_frametime);
}

void CL_RelinkEntities (void)
{
	const int *list;
	int n, k, action;
	float frac;
	cl_actor_t actor = {0};
#if defined(H2W_INTEGRATED)
	if (HWCL_Active ())
		frac = HWCL_LerpPoint ();
	else
#endif
	frac = h2_cl_lerp (&cl.time, cl.mtime, cl_nolerp.integer, cls.timedemo);
	CL_Muzzle_BeginFrame ();
	h2_cl_begin (&cl_relink_state, &cl_numvisedicts, frac, cl.mvelocity, cl.velocity,
		     cl.mviewangles, cl.viewangles, cls.demoplayback, intro_playing);
	cl_relink_frame_t frame = {
		CL_LightPool (), cl.mtime[0], frac, gl_flashintensity.value, cl.viewentity,
		r_lerpmove.integer, chase_active.integer, r_dlight_profiles.integer, r_dynamic.integer,
		gl_extra_dynamic_lights.integer, gl_torch_dlight.integer, gl_missile_glows.integer,
		gl_coloredlight.integer, CL_RENDERER, &cl_entity_layout,
		offsetof(qmodel_t, type), offsetof(qmodel_t, flags), offsetof(qmodel_t, light_profile),
		cl_visedicts, &cl_numvisedicts, MAX_VISEDICTS
	};
	while ((action = h2_cl_relink (&frame, &actor, cl_entities, cl.num_entities)))
	{
		entity_t *ent = &cl_entities[actor.index];
		int applied, pflags, trail;
		float *glow;
		if (action == CL_LINK_REMOVE)
		{
			R_RemoveEfrags (ent);
			continue;
		}
		applied = CL_Muzzle_Apply (ent, actor.oldorg);
		if (!h2_cl_visuals (&frame, &actor, ent, applied,
				    applied && QuakeEffects_ClientLights (FS_QuakeMode (), actor.index, cl.maxclients)))
			continue;
		if (actor.darkfield)
			R_DarkFieldParticles (ent);
		pflags = R_GetPimpFlags (ent, &glow);
#ifdef GLQUAKE
		if (actor.alias_flash)
			R_AliasMuzzleFlash (actor.index, false);
#endif
		if (actor.muzzle)
		{
			vec3_t right, up;
			AngleVectors (ent->angles, actor.forward, right, up);
		}
		trail = h2_cl_submit (&frame, &actor, ent, pflags, glow, R_GetEntityModelFlags (ent));
		if (trail >= 0)
		{
			R_RocketTrail (actor.oldorg, ent->origin, trail);
			h2_cl_publish (&frame, &actor, ent);
		}
	}
	n = R_GetPimpSelfOnly (&list);
	for (k = 0; k < n; k++)
	{
		int key = list[k];
		pimp_override_t *pimp = R_GetPimpOverride (key);
		if (pimp)
			h2_cl_self_light (&frame.pool, key, cl_entities[key].msgtime, pimp->self_light,
					  pimp->ex_flags, pimp->model ? pimp->model->ex_flags : 0,
					  pimp->origin, pimp->glow_settings);
	}
}
#undef CL_RENDERER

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
