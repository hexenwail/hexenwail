/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only layout and wire constants for sv_send_hw.rs.
 */
#include "quakedef.h"

_Static_assert (PRINT_HIGH == 2 && _PRINT_NORMAL == 0, "HW overflow reporting");
_Static_assert (MAX_CLIENTS == 32 && sizeof (client_state_t) == sizeof (int), "client mask and state");
_Static_assert (cs_free == 0 && cs_zombie == 1 && cs_connected == 2 && cs_spawned == 3,
                "Rust HW client states");
_Static_assert (MAX_DATAGRAM == 1400, "send buffer size");
_Static_assert (MAX_PLAYER_CLASS == 6, "player model table");
_Static_assert (MAX_CL_STATS == 32, "stats array");
_Static_assert (EF_MUZZLEFLASH == 2, "shared server muzzle flash bit");
_Static_assert (svc_damage == 19 && svc_setangle == 10, "shared client feedback opcodes");
_Static_assert (svc_updatestat == 3 && svc_updatestatlong == 38, "HW stat opcodes");
_Static_assert (svc_chokecount == 44 && svc_targetupdate == 69 && svc_update_piv == 72, "HW client opcodes");
_Static_assert (svc_maxspeed == 49 && svc_entgravity == 50, "HW prediction opcodes");
_Static_assert (svc_updatedminfo == 75 && svc_updatesiegelosses == 78, "HW scoreboard opcodes");
_Static_assert (sizeof (((client_t *)0)->PIV) == sizeof (unsigned int), "PIV mask");
_Static_assert (sizeof (((netchan_t *)0)->cleartime) == sizeof (double), "cleartime");
_Static_assert (sizeof (((server_t *)0)->next_PIV_time) == sizeof (double) &&
                sizeof (((server_t *)0)->time) == sizeof (double), "PIV clock");
_Static_assert (sizeof (string_t) == sizeof (int) && sizeof (((edict_t *)0)->v.dmg_inflictor) == sizeof (int),
                "edict references");

#define C(member) offsetof (client_t, member)
#define V(member) offsetof (edict_t, v.member)
const struct {
	client_t *clients;
	edict_t **edicts;
	int *num_edicts;
	const char **models;
	double *time, *next_piv;
	float **def_losses, **att_losses;
	sizebuf_t *datagram, *reliable;
	size_t client_size, state, spectator, sendinfo, maxspeed, entgravity, edict, name, playerclass;
	size_t client_datagram, send_message, old_frags, stats, spec_track, chokecount, netchan;
	size_t message, cleartime, piv, last_piv;
	size_t origin, angles, effects, mins, maxs, hull, frags, weaponmodel, level, deadflag;
	size_t fixangle, wpn_sound, targ_ang, targ_pitch, targ_dist, dmg_take, dmg_save, dmg_inflictor;
	int max_models, stat_weapon, connected, spawned, nodraw, siege;
} SvSendHw_TargetFacts = {
	svs.clients, &sv.edicts, &sv.num_edicts, sv.model_precache,
	&sv.time, &sv.next_PIV_time, &sv_globals.defLosses, &sv_globals.attLosses,
	&sv.datagram, &sv.reliable_datagram,
	sizeof (client_t), C(state), C(spectator), C(sendinfo), C(maxspeed), C(entgravity), C(edict), C(name), C(playerclass),
	C(datagram), C(send_message), C(old_frags), C(stats), C(spec_track), C(chokecount), C(netchan),
	C(netchan.message), C(netchan.cleartime), C(PIV), C(LastPIV),
	V(origin), V(angles), V(effects), V(mins), V(maxs), V(hull), V(frags), V(weaponmodel), V(level), V(deadflag),
	V(fixangle), V(wpn_sound), V(targAng), V(targPitch), V(targDist), V(dmg_take), V(dmg_save), V(dmg_inflictor),
	MAX_MODELS, STAT_WEAPON, cs_connected, cs_spawned, EF_NODRAW, DM_SIEGE
};
