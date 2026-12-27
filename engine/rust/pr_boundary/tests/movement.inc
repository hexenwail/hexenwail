/* SPDX-License-Identifier: GPL-2.0-or-later
 * One unobstructed flight through a trigger. Use the real checked walk,
 * goal, pursuit and world-link code; the C interpreter oracle enters the
 * same touch directly so its fatal exit crosses no Rust stack. */
#include "callback_test.h"
#include "yaw.inc"
#define VM_CALLBACKS
#include "pr_walkmove.h"
#ifndef H2W
#include "goal.inc"
float Cvar_VariableValue(const char *name)
{
	CHECK(!strcmp(name, "jsp_monstermovement"));
	return 1;
}
eval_t *GetEdictFieldValue(edict_t *ed, const char *field)
{
	(void)ed; (void)field;
	return NULL; /* no ghost fields in this image */
}
#endif
#undef VM_CALLBACKS

void SV_DebugMoveStep_Log(const edict_t *ent, const trace_t *trace, const char *fmt, ...)
{
	(void)ent; (void)trace; (void)fmt;
}
void SV_DebugMoveStep_DumpMovers(const vec3_t foot) { (void)foot; abort(); }
qboolean SV_DebugMoveStep_Call(const edict_t *ent, const vec3_t mins, const vec3_t maxs,
                              qboolean ok, const char *why)
{
	(void)ent; (void)mins; (void)maxs; (void)why;
	return ok;
}

#define SV_RunThink reference_think
#include "think.inc"
#undef SV_RunThink
#ifndef H2W
double host_frametime;
#endif
extern int WorldLink_WalkPending(void);
areanode_t sv_areanodes[AREA_NODES];
static edict_t actors[5];
enum { MOVER = 1, TRIGGER, ENEMY, LATER };
static int touches;

static void prepare_world(void)
{
	static mclipnode_t clip;
	static mplane_t plane;
	static mleaf_t leaf;
	static float time_value;
	static vec3_t normal;
	/* The actor's hull has a single split, empty on either side. */
	clip.children[0] = clip.children[1] = CONTENTS_EMPTY;
	plane.type = 2;
	for (int i = 0; i < MAX_MAP_HULLS; ++i) {
		world.hulls[i].planes = &plane;
		world.hulls[i].clipnodes = &clip;
	}
	leaf.contents = CONTENTS_EMPTY;
	world.nodes = (mnode_t *)&leaf;
	world.leafs = &leaf;
	world.type = mod_brush;
	for (int i = 0; i < 3; ++i) {
		world.mins[i] = -256;
		world.maxs[i] = 256;
	}
	sv.models[1] = sv.worldmodel = &world;
	sv.edicts = actors;
	sv.num_edicts = sizeof(actors) / sizeof(actors[0]);
	sv_globals.time = &time_value;
	sv_globals.trace_plane_normal = &normal;
	actors[0].v.solid = SOLID_BSP;
	actors[0].v.movetype = MOVETYPE_PUSH;
	actors[0].v.modelindex = 1;
	actors[MOVER].v.solid = SOLID_SLIDEBOX;
	actors[MOVER].v.flags = FL_FLY;
	actors[ENEMY].v.origin[0] = 100;
	actors[ENEMY].v.absmin[0] = 100;
	host_frametime = 0.02;
	actors[MOVER].v.think = 1;
	actors[MOVER].v.nextthink = 0.01f;
	SV_ClearWorld();
	/* A second intersecting trigger makes continuation after failure fatal
	 * to the test. It is absent in the successful single-touch controls. */
	for (int i = TRIGGER; i <= LATER; i += LATER - TRIGGER) {
		if (i == LATER && (test == RESUME || test == EFFECT_OK || test == GOAL_OK || test == PURSUE_OK)) break;
		edict_t *trigger = &actors[i];
		trigger->v.solid = SOLID_TRIGGER;
		trigger->v.touch = test == ENTRY ? 7 : 2;
		trigger->v.origin[0] = 20;
		for (int k = 0; k < 3; ++k) {
			trigger->v.mins[k] = -12;
			trigger->v.maxs[k] = 12;
		}
		CHECK(!World_TryLinkEdict(trigger, false));
	}
}

/* At the narrow status ABI, retain the complete action in C until the
 * outermost driver regains control. Never enter another invocation if an
 * inner caller already failed. */
int PR_TryExecuteProgram(func_t function, const char *name)
{
	CHECK(protocol); /* The original calls QC directly, never through Rust. */
	CHECK(!pending.tag);
	if (!strcmp(name, "touch")) {
		CHECK(WorldLink_WalkPending());
		CHECK(self == TRIGGER * pr_edict_size && other == MOVER * pr_edict_size);
		CHECK(++touches == 1 && actors[MOVER].v.origin[0] > 18);
	} else {
		CHECK(!strcmp(name, "think in SV_RunThink") && function == 1);
		CHECK(!actors[MOVER].v.nextthink && *sv_globals.time == 0.01f);
		CHECK(self == MOVER * pr_edict_size && other == 0);
	}
	struct action result = drive(function);
	if (result.tag == DONE) {
		CHECK(!pending.tag);
		return 0;
	}
	if (!pending.tag) pending = result;
	CHECK(result.tag == pending.tag && result.value == pending.value);
	return 1;
}

static struct action move_builtin(int number)
{
	pr_globals[OFS_PARM0] = 22;
	pr_globals[OFS_PARM1] = 22;
	if (pr_argc == 3) {
		actors[MOVER].v.goalentity = actors[MOVER].v.enemy = ENEMY * pr_edict_size;
		put_int(OFS_PARM1, ENEMY * pr_edict_size);
		pr_globals[OFS_PARM2] = 100;
	}
	if (!protocol) {
		int saved = other;
		self = TRIGGER * pr_edict_size;
		other = MOVER * pr_edict_size;
		run_vm(actors[TRIGGER].v.touch);
		self = MOVER * pr_edict_size;
		other = saved;
		CHECK(pr_globals[OFS_RETURN] == 23);
#ifdef H2W
		/* Classic HW movetogoal leaves the touch return slot alone. */
		if (number != 67)
#endif
			pr_globals[OFS_RETURN] = 1;
	} else {
		int status;
		switch (number) {
		case 32: status = PF_TryWalkMove(); break;
#ifdef H2W
		case 67: status = Move_TryMoveToGoal(); break;
#else
		case 67: status = PF_TryMoveToGoal(); break;
#endif
		default: abort();
		}
		CHECK(!WorldLink_WalkPending() && touches == 1);
		CHECK(!!status == !!pending.tag);
	}
	return pending;
}
