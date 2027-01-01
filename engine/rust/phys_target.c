/* phys_target.c -- the facts engine/rust/src/sv_phys.rs needs from this
 * target's own headers and globals.  See phys_target.h.  Every target
 * compiles this file with its own include path and defines; nothing here is
 * game logic, each value is an offsetof, a header constant or one global.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "quakedef.h"
#include "phys_target.h"
#include "quake_sound.h"

/* sv_phys.c's cvars; no header declares them */
extern	cvar_t	sv_maxvelocity;
#ifndef H2W
const int sv_aot_friction = USE_AOT_FRICTION;
extern	cvar_t	sv_gravity;
extern	cvar_t	sv_gameplayfix_elevators;
extern	cvar_t	sv_nostep;
extern	cvar_t	sv_freezenonclients;
#endif

#define V(member)	offsetof (entvars_t, member)

const phys_target_facts_t Phys_TargetFacts =
{
	V(velocity), V(nextthink), V(think), V(hoverz),
	SOLID_PHASE, MOVETYPE_WALK, MOVETYPE_FLYMISSILE, MOVETYPE_BOUNCE,
	MOVETYPE_BOUNCEMISSILE, MOVETYPE_SWIM,
	V(ltime), V(avelocity), V(watertype), V(blocked),
	MOVETYPE_NONE, MOVETYPE_NOCLIP, MOVETYPE_FOLLOW, MAX_EDICTS,
	V(oldorigin), V(waterlevel), V(v_angle),
	FL_WATERJUMP, MOVETYPE_STEP, MOVETYPE_TOSS, MOVETYPE_FLY,
	V(movechain), V(chainmoved),
#ifdef H2W
	V(lastruntime),
#else
	0,
#endif
	offsetof (edict_t, spawnwalk),
	FL_MOVECHAIN_ANGLE, MOVETYPE_PUSHPULL,
#ifdef H2W
	MAX_CLIENTS, 0, 0
#else
	0, V(frame), offsetof (edict_t, sendinterval)
#endif
};

float Phys_MaxVelocity (void)
{
	return sv_maxvelocity.value;
}

float Phys_Gravity (void)
{
#ifdef H2W
	return movevars.gravity;
#else
	return sv_gravity.value;
#endif
}

int Phys_EdictSize (void)
{
	return pr_edict_size;
}

int Phys_NumEdicts (void)
{
	return sv.num_edicts;
}

#ifndef H2W
int Phys_MaxClients (void)
{
	return svs.maxclients;
}

int Phys_MapChecks (void)
{
	return map_checks.integer;
}

float Phys_Elevators (void)
{
	return sv_gameplayfix_elevators.value;
}

int Phys_NoStep (void)
{
	return sv_nostep.integer;
}

int Phys_ClientActive (int num)
{
	return svs.clients[num - 1].active;
}

int Phys_PlayerPreThink (void)
{
	return *sv_globals.PlayerPreThink;
}

int Phys_PlayerPostThink (void)
{
	return *sv_globals.PlayerPostThink;
}
#endif

float *Phys_ForceRetouch (void)
{
	return sv_globals.force_retouch;
}

int Phys_StartFrame (void)
{
	return *sv_globals.StartFrame;
}

#ifndef H2W
int *Phys_PhysicsWalk (void)
{
	return &sv_physics_walk;
}

double *Phys_SvTimePtr (void)
{
	return &sv.time;
}

int Phys_FreezeNonClients (void)
{
	return sv_freezenonclients.integer;
}
#else

float *Phys_FrameTimeGlobal (void)
{
	return sv_globals.frametime;
}

int *Phys_Newmis (void)
{
	return sv_globals.newmis;
}
#endif

const char *Phys_WaterSound (void)
{
#ifndef H2W
	if (progs && progs->crc == 5927)
		return QUAKE_SOUND_PREFIX "misc/h2ohit1.wav";
#endif
	return "misc/hith2o.wav";
}

#ifdef H2W
float Phys_MinTic (void)
{
	return sv_mintic.value;
}

float Phys_MaxTic (void)
{
	return sv_maxtic.value;
}
#endif
