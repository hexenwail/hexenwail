/* phys_target.h -- the per-target facts engine/rust/src/sv_phys.rs reads,
 * beyond the ones world_target.h already carries.
 *
 * Keep the target-specific cvars and server layouts out of world_target.c
 * so the world and monster movement harnesses do not need physics state.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef PHYS_TARGET_H
#define PHYS_TARGET_H

#include <stddef.h>

typedef struct phys_target_facts_s
{
	/* entvars_t members, relative to v */
	size_t	v_velocity, v_nextthink, v_think, v_hoverz;
	/* header constants */
	int	solid_phase, movetype_walk, movetype_flymissile, movetype_bounce;
	int	movetype_bouncemissile, movetype_swim;
	/* the pushers (sv_phys_push.rs): entvars_t members, relative to v */
	size_t	v_ltime, v_avelocity, v_watertype, v_blocked;
	/* header constants; max_edicts sizes the pushers' moved lists */
	int	movetype_none, movetype_noclip, movetype_follow, max_edicts;
	/* walking (sv_phys_walk.rs): entvars_t members, relative to v */
	size_t	v_oldorigin, v_waterlevel, v_v_angle;
	/* header constants */
	int	fl_waterjump, movetype_step, movetype_toss, movetype_fly;
	/* the movetype dispatch (sv_phys_move.rs): entvars_t members, relative
	 * to v; lastruntime is HexenWorld's alone (0 in Hexen II) */
	size_t	v_movechain, v_chainmoved, v_lastruntime;
	/* edict_t's spawnwalk, outside v (#138) */
	size_t	edict_spawnwalk;
	/* header constants; max_clients is HexenWorld's MAX_CLIENTS (0 in
	 * Hexen II, which walks svs.maxclients) */
	int	fl_movechain_angle, movetype_pushpull, max_clients;
	size_t	v_frame, edict_sendinterval; /* jsHexen2 timing, Hexen II only */
} phys_target_facts_t;

extern const phys_target_facts_t	Phys_TargetFacts;

/* sv_maxvelocity.value */
float		Phys_MaxVelocity (void);
/* Hexen II: sv_gravity.value.  HexenWorld: movevars.gravity, which
 * SV_AddGravity reads there in place of the cvar. */
float		Phys_Gravity (void);
/* pr_edict_size and sv.num_edicts, for the entity walk */
int		Phys_EdictSize (void);
int		Phys_NumEdicts (void);
/* Shared VM frame entry points. */
float		*Phys_ForceRetouch (void);
int		Phys_StartFrame (void);
#ifndef H2W
/* Hexen II has a runtime client limit and a server-side player walk. */
int		Phys_MaxClients (void);
int		Phys_MapChecks (void);
float		Phys_Elevators (void);
int		Phys_NoStep (void);
int		Phys_ClientActive (int num);
int		Phys_PlayerPreThink (void);
int		Phys_PlayerPostThink (void);
int		*Phys_PhysicsWalk (void);
double		*Phys_SvTimePtr (void);
int		Phys_FreezeNonClients (void);
#else
float		*Phys_FrameTimeGlobal (void);
int		*Phys_Newmis (void);
float		Phys_MinTic (void);
float		Phys_MaxTic (void);
#endif
/* The sound SV_CheckWaterTransition plays: Hexen II's misc/hith2o.wav, or
 * Quake's misc/h2ohit1.wav (under its private name, quake_sound.h) when
 * Quake's own gamecode is running (#997),
 * since that is the one its world.qc precached */
const char	*Phys_WaterSound (void);

#endif	/* PHYS_TARGET_H */
