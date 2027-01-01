/* world_target.c -- the facts engine/rust/src/world_hull.rs needs from this
 * target's own headers.  See world_target.h for why they cannot live in the
 * archive.  Every target compiles this file with its own include path and
 * defines, so `quakedef.h` here is the target's: the GL client's qmodel_t is
 * gl_model.h's, h2ded's is sv_model.h's, hwsv's entvars_t is HexenWorld's.
 * Nothing here is game logic: each value is an offsetof or a header constant,
 * and each function returns one member of sv.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "world_target.h"

/* Shared Rust world_consts and movetypes, checked with each target's headers. */
COMPILE_TIME_ASSERT(world_spawn_parms, NUM_SPAWN_PARMS == 16 &&
	sizeof (((client_t *) 0)->spawn_parms) == NUM_SPAWN_PARMS * sizeof (float));
COMPILE_TIME_ASSERT(world_nodraw, EF_NODRAW == 0x80);
COMPILE_TIME_ASSERT(world_player_classes, CLASS_PALADIN == 1 && CLASS_CLERIC == 2 &&
	CLASS_NECROMANCER == 3 && CLASS_THIEF == 4 && CLASS_DEMON == 5);
COMPILE_TIME_ASSERT(world_crouch, HULL_CROUCH == 4 && FL2_CROUCHED == 4096);
#ifdef H2W
COMPILE_TIME_ASSERT(world_siege, CLASS_DWARF == 6 && DM_SIEGE == 3);
#endif
COMPILE_TIME_ASSERT(world_solid_kinds, SOLID_NOT == 0 && SOLID_TRIGGER == 1 &&
	SOLID_BBOX == 2 && SOLID_SLIDEBOX == 3 && SOLID_BSP == 4 && SOLID_PHASE == 5);
COMPILE_TIME_ASSERT(world_entity_flags, FL_FLY == 1 && FL_SWIM == 2 &&
	FL_MONSTER == 32 && FL_ITEM == 256 && FL_ONGROUND == 512 && FL_PARTIALGROUND == 1024);
COMPILE_TIME_ASSERT(world_pvs_layout, CONTENTS_SOLID == -2 && MAX_MAP_LEAFS == 65535);
COMPILE_TIME_ASSERT(world_movetype_push, MOVETYPE_PUSH == 7);
COMPILE_TIME_ASSERT(world_move_modes, MOVE_NORMAL == 0 && MOVE_NOMONSTERS == 1 &&
	MOVE_MISSILE == 2 && MOVE_WATER == 3 && MOVE_PHASE == 4);

#define V(member)	offsetof (entvars_t, member)

const world_target_facts_t World_TargetFacts =
{
	offsetof (edict_t, v),
	V(solid), V(movetype), V(modelindex), V(hull), V(flags), V(spawnflags),
	V(origin), V(mins), V(maxs),
	offsetof (qmodel_t, type), offsetof (qmodel_t, hulls),
	sizeof (hull_t),
	offsetof (edict_t, free), offsetof (edict_t, area),
	offsetof (edict_t, num_leafs), offsetof (edict_t, leafnums),
	V(touch), V(absmin), V(absmax), V(angles),
	offsetof (mnode_t, contents), offsetof (mnode_t, plane),
	offsetof (mnode_t, children), sizeof (mleaf_t),
	offsetof (qmodel_t, mins), offsetof (qmodel_t, maxs),
	offsetof (qmodel_t, nodes), offsetof (qmodel_t, leafs),
	offsetof (qmodel_t, numleafs),
	V(size), V(owner), V(classname),
	V(enemy), V(view_ofs), V(groundentity), V(ideal_yaw), V(goalentity),
	mod_brush, MAX_ENT_LEAFS, AREA_DEPTH, AREA_NODES,
#ifdef SOLID_GHOST
	SOLID_GHOST,
#else
	-1,
#endif
#ifdef FL_HUNTFACE
	FL_HUNTFACE, FL_NOZ, FL_SET_TRACE
#else
	0, 0, 0
#endif
};

struct qmodel_s **World_SvModels (void)
{
	return sv.models;
}

struct edict_s *World_SvEdicts (void)
{
	return sv.edicts;
}

struct qmodel_s *World_SvWorldModel (void)
{
	return sv.worldmodel;
}

double World_SvTime (void)
{
	return sv.time;
}


int *World_GlobalSelf (void)
{
	return sv_globals.self;
}

int *World_GlobalOther (void)
{
	return sv_globals.other;
}

float *World_GlobalTime (void)
{
	return sv_globals.time;
}

void World_TraceGlobals (world_trace_globals_t *out)
{
	out->allsolid = sv_globals.trace_allsolid;
	out->startsolid = sv_globals.trace_startsolid;
	out->fraction = sv_globals.trace_fraction;
	out->inwater = sv_globals.trace_inwater;
	out->inopen = sv_globals.trace_inopen;
	out->endpos = *sv_globals.trace_endpos;
	out->plane_normal = *sv_globals.trace_plane_normal;
	out->plane_dist = sv_globals.trace_plane_dist;
	out->ent = sv_globals.trace_ent;
}
