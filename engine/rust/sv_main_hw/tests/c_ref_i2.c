/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_i2.c -- the C original of HexenWorld's server init (sv_main.c's
 * SV_Callback_Serverinfo, SV_InitLocal and SV_Init, #469 slice I2), as one
 * translation unit, for the differential harness.  run_i2_harness.sh
 * compiles it with -DSV_FIXTURE naming sv_main_hw_i2.c and -DREF_PREFIX
 * naming a prefix, so it and the Rust link into one binary: c_ for the C as
 * the source reads in IEEE arithmetic, f_ for the same C under the engine's
 * -O2 -ffast-math.  SV_Init is renamed with the prefix; SV_InitLocal and
 * SV_Callback_Serverinfo are static in the original, so each copy keeps its
 * own, and the harness reaches the callback through the pointer SV_InitLocal
 * hands Cvar_SetCallback, as the engine's cvar code does.
 *
 * Below are the declarations sv_main.c makes, above the moved code, of what
 * it does not define (the Rust statics, the packet-filter commands,
 * SV_InitNet, the sv_phys.c, pr_cmds.c and sv_move.c cvars,
 * SV_DebugMoveStep_Changed),
 * as sv_main.c made them.  The callees are not renamed: SV_InitNet,
 * SZ_Init, Info_SetValueForKey and Info_SetValueForStarKey are the Rust
 * archive's (the engine's, which both sides call), the rest the harness's;
 * the globals and cvars are the harness's storage, standing for sv_main.c's
 * own.
 */

#include "quakedef.h"
#include "huffman.h"

#define REF_CAT2(a, b)	a##b
#define REF_CAT(a, b)	REF_CAT2(a, b)
#define REF(name)	REF_CAT(REF_PREFIX, name)

/* sv_main.c's own cvars and globals that no header declares */
extern	cvar_t	sv_mintic, sv_maxtic;
extern	cvar_t	coop, deathmatch, fraglimit, timelimit, teamplay, samelevel;
extern	cvar_t	randomclass, damageScale, shyRespawn, spartanPrint;
extern	cvar_t	meleeDamScale, manaScale, tomeMode, tomeRespawn, w2Respawn;
extern	cvar_t	altRespawn, fixedLevel, autoItems, easyFourth, patternRunner;
extern	cvar_t	spawn, maxclients, maxspectators;
extern	cvar_t	allow_download, allow_download_skins, allow_download_models;
extern	cvar_t	allow_download_sounds, allow_download_maps;
extern	cvar_t	sv_phs, sv_namedistance, sv_ce_scale, sv_ce_max_size;
extern	int	sv_protocol;
extern	int	host_hunklevel;
extern	char	localmodels[MAX_MODELS][8];

/* sv_main.c's declarations, as it made them */
extern	cvar_t	timeout;
extern	cvar_t	zombietime;
extern	cvar_t	password;
extern	cvar_t	spectator_password;

extern	cvar_t	sv_maxvelocity;
extern	cvar_t	sv_gravity;
extern	cvar_t	sv_aim;
extern	cvar_t	sv_stopspeed;
extern	cvar_t	sv_spectatormaxspeed;
extern	cvar_t	sv_accelerate;
extern	cvar_t	sv_airaccelerate;
extern	cvar_t	sv_wateraccelerate;
extern	cvar_t	sv_friction;
extern	cvar_t	sv_waterfriction;
extern	cvar_t	sv_debugmovestep;
extern void SV_DebugMoveStep_Changed (cvar_t *var);

extern	cvar_t	rcon_password;

extern	cvar_t	filterban;

void SV_AddIP_f (void);
void SV_RemoveIP_f (void);
void SV_ListIP_f (void);
void SV_WriteIP_f (void);

void SV_InitNet (void);

#define SV_Init		REF(SV_Init)

void SV_Init (void);

#include SV_FIXTURE
