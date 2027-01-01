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

_Static_assert (MOVETYPE_NONE == 0 && MOVETYPE_WALK == 3 && MOVETYPE_STEP == 4 &&
		MOVETYPE_FLY == 5 && MOVETYPE_TOSS == 6 && MOVETYPE_PUSH == 7 &&
		MOVETYPE_NOCLIP == 8 && MOVETYPE_FLYMISSILE == 9 && MOVETYPE_BOUNCE == 10 &&
		MOVETYPE_BOUNCEMISSILE == 11 && MOVETYPE_FOLLOW == 12 &&
		MOVETYPE_PUSHPULL == 13 && MOVETYPE_SWIM == 14, "Rust physics movetypes");
_Static_assert (FL_WATERJUMP == 2048, "Rust water jump flag");

#ifndef H2W
const int sv_aot_friction = USE_AOT_FRICTION;
#endif

#define V(member)	offsetof (entvars_t, member)

const phys_target_facts_t Phys_TargetFacts =
{
	V(velocity), V(nextthink), V(think), V(hoverz),
	SOLID_PHASE,
	V(ltime), V(avelocity), V(watertype), V(blocked),
	MAX_EDICTS,
	V(oldorigin), V(waterlevel), V(v_angle),
	V(movechain), V(chainmoved),
#ifdef H2W
	V(lastruntime),
#else
	0,
#endif
	offsetof (edict_t, spawnwalk),
	FL_MOVECHAIN_ANGLE,
#ifdef H2W
	MAX_CLIENTS, 0, 0
#else
	0, V(frame), offsetof (edict_t, sendinterval)
#endif
};

int Phys_NumEdicts (void)
{
	return sv.num_edicts;
}

#ifndef H2W
int Phys_MaxClients (void)
{
	return svs.maxclients;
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
double *Phys_SvTimePtr (void)
{
	return &sv.time;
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
