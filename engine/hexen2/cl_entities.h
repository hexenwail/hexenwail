/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Host half of cl_entities.rs. Entity/model storage belongs to the target;
 * Rust only borrows these fields between synchronous renderer callbacks. */
#include <stddef.h>

typedef struct {
	size_t stride, model, force, baseline, msgtime, msg_origins, origin, msg_angles, angles;
	size_t previousorigin, currentorigin, previousangles, currentangles;
	size_t start, window, lerpflags, finish;
} cl_entity_layout_t;
#define CL_OFFSET(field) offsetof(entity_t, field)
static const cl_entity_layout_t cl_entity_layout = {
	sizeof(entity_t), CL_OFFSET(model), CL_OFFSET(forcelink), CL_OFFSET(baseline.flags),
	CL_OFFSET(msgtime), CL_OFFSET(msg_origins), CL_OFFSET(origin), CL_OFFSET(msg_angles),
	CL_OFFSET(angles), CL_OFFSET(previousorigin), CL_OFFSET(currentorigin),
	CL_OFFSET(previousangles), CL_OFFSET(currentangles), CL_OFFSET(movelerpstart),
	CL_OFFSET(movelerptime), CL_OFFSET(lerpflags), CL_OFFSET(lerpfinish)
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
} cl_relink_frame_t;

typedef struct {
	int index, effects, quake, darkfield, alias_flash, muzzle, trail, trail_light;
	vec3_t oldorg, forward;
} cl_actor_t;

enum { CL_LINK_END, CL_LINK_REMOVE, CL_LINK_MUZZLE };
extern void h2_cl_clear (void *, size_t, void *, int, size_t);
extern void h2_cl_clear_pools (void *, size_t, void *, size_t, void *, size_t, void *, size_t);
extern efrag_t *h2_cl_link_pool (efrag_t *, int, byte *, byte *, byte *, byte *, byte *, byte *);
extern void h2_cl_present (cl_relink_state_t *, int *);
extern float h2_cl_lerp (double *, double *, int, int);
extern void h2_cl_begin (cl_relink_state_t *, int *, float, vec3_t *, float *, vec3_t *, float *, int, int);
extern int h2_cl_relink (const cl_entity_layout_t *, entity_t *, int, const cl_relink_frame_t *, cl_actor_t *);
extern int h2_cl_visuals (const cl_relink_frame_t *, cl_actor_t *, int, int *, int, int, int);
extern void h2_cl_lights (const cl_relink_frame_t *, cl_actor_t *, const float *, int, int, const float *,
			  int, int, const model_light_t *, int);
extern void h2_cl_publish (const cl_relink_frame_t *, const cl_actor_t *, const float *, int *, int, int,
			   int *, entity_t *, entity_t **, int *, int);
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

static void CL_RelinkEntities (void)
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
		gl_coloredlight.integer, CL_RENDERER
	};
	while ((action = h2_cl_relink (&cl_entity_layout, cl_entities, cl.num_entities, &frame, &actor)))
	{
		entity_t *ent = &cl_entities[actor.index];
		int applied, pflags;
		float *glow;
		if (action == CL_LINK_REMOVE)
		{
			R_RemoveEfrags (ent);
			continue;
		}
		applied = CL_Muzzle_Apply (ent, actor.oldorg);
		if (!h2_cl_visuals (&frame, &actor, applied, (int *)&ent->forcelink, ent->effects,
				    ent->lerpflags, applied && QuakeEffects_ClientLights (FS_QuakeMode (), actor.index, cl.maxclients)))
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
		h2_cl_lights (&frame, &actor, ent->origin, ent->alpha, pflags, glow, ent->model->type,
			      ent->model->flags, ent->model->light_profile, R_GetEntityModelFlags (ent));
		if (actor.trail >= 0)
			R_RocketTrail (actor.oldorg, ent->origin, actor.trail);
		h2_cl_publish (&frame, &actor, ent->origin, (int *)&ent->forcelink, ent->model->type,
			       ent->alpha, &ent->drawflags, ent, cl_visedicts, &cl_numvisedicts, MAX_VISEDICTS);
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
