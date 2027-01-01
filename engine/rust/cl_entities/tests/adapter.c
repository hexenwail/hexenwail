/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Compile the listen host’s renderer bindings against the replay services.
 */
#include "quakedef.h"
#include "cl_entities.h"
#include "texteff.h"
#include "reset.inc"
struct cl_entity_layout {
	size_t stride, model, force, baseline, msgtime, msg_origins, origin, msg_angles, angles;
	size_t previousorigin, currentorigin, previousangles, currentangles;
	size_t start, window, lerpflags, finish;
	size_t effects, alpha, drawflags;
};
#define CL_OFFSET(field) offsetof(entity_t, field)
const struct cl_entity_layout cl_entity_layout = {
	sizeof(entity_t), CL_OFFSET(model), CL_OFFSET(forcelink), CL_OFFSET(baseline.flags),
	CL_OFFSET(msgtime), CL_OFFSET(msg_origins), CL_OFFSET(origin), CL_OFFSET(msg_angles),
	CL_OFFSET(angles), CL_OFFSET(previousorigin), CL_OFFSET(currentorigin),
	CL_OFFSET(previousangles), CL_OFFSET(currentangles), CL_OFFSET(movelerpstart),
	CL_OFFSET(movelerptime), CL_OFFSET(lerpflags), CL_OFFSET(lerpfinish),
	CL_OFFSET(effects), CL_OFFSET(alpha), CL_OFFSET(drawflags)
};
#undef CL_OFFSET
/* Standalone relink links neither engine storage nor the demo module. */
client_state_t cl;
client_static_t cls;
efrag_t		cl_efrags[MAX_EFRAGS];
entity_t	cl_entities[MAX_EDICTS];
entity_t	cl_static_entities[MAX_STATIC_ENTITIES];
lightstyle_t	cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t	cl_dlights[MAX_DLIGHTS];

int		cl_numvisedicts;

entity_t	*cl_visedicts[MAX_VISEDICTS];
cvar_t cl_nolerp, r_lerpmove, r_dlight_profiles;
const struct {
	double *time, *times;
	vec3_t *speeds, *velocity, *views, *angles;
	const qboolean *demo, *timedemo;
	const int *view, *count, *clients;
	entity_t **visible;
	int *visible_count;
} CL_ReplayFrame = {
	&cl.time, cl.mtime, cl.mvelocity, &cl.velocity, cl.mviewangles, &cl.viewangles,
	&cls.demoplayback, &cls.timedemo, &cl.viewentity, &cl.num_entities, &cl.maxclients,
	cl_visedicts, &cl_numvisedicts
};
#include <setjmp.h>
static jmp_buf trail_abort;
#define TRAIL_ABORT trail_abort
void CL_RelinkEntities(void);
#include "schedule.h"

int Host_TryRocketTrail(vec3_t start, vec3_t end, int type)
{
	if (setjmp(trail_abort)) return 1;
	R_RocketTrail(start, end, type);
	return 0;
}

extern int CL_TryRelinkEntities(void);
void CL_RelinkEntities(void)
{
	if (CL_TryRelinkEntities()) longjmp(abort_frame, 1);
}
