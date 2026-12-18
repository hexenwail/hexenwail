/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld-only storage, layout and wire constants for sv_send_hw.rs.
 */
#include "quakedef.h"

/* Set per map by SV_FindModelNumbers, read by sv_ents_hw.rs. Index 5, the
 * sixth class, is never assigned and stays zero, as in sv_send.c. */
int sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS];
int sv_ravenmodel, sv_raven2model;

extern cvar_t sv_namedistance;

_Static_assert (MAX_CLIENTS == 32 && sizeof (client_state_t) == sizeof (int), "client mask and state");
_Static_assert (cs_free == 0 && cs_zombie < cs_connected && cs_connected < cs_spawned, "client state order");
_Static_assert (MAX_DATAGRAM == 1400, "send buffer size");
_Static_assert (MAX_PLAYER_CLASS == 6, "player model table");
_Static_assert (MAX_CL_STATS == 32, "stats array");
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
	client_t **host_client;
	edict_t **edicts;
	int *num_edicts, *edict_size;
	const char **models;
	int *players, *missile, *raven, *raven2;
	double *time, *next_piv;
	float **def_losses, **att_losses;
	sizebuf_t *datagram, *reliable;
	int *dm_mode;
	float *name_distance;
	size_t client_size, state, spectator, sendinfo, maxspeed, entgravity, edict, name, playerclass;
	size_t client_datagram, send_message, old_frags, stats, spec_track, chokecount, netchan;
	size_t message, cleartime, piv, last_piv;
	size_t origin, angles, effects, mins, maxs, hull, frags, weaponmodel, level, deadflag;
	size_t fixangle, wpn_sound, targ_ang, targ_pitch, targ_dist, dmg_take, dmg_save, dmg_inflictor;
	int max_models, stat_weapon, connected, spawned, nodraw, muzzleflash, siege;
	int choke, damage, setangle, target, stat, stat_long, dminfo, siege_losses, update_piv, gravity, speed;
	int high;
	unsigned int normal;
} SvSendHw_TargetFacts = {
	svs.clients, &host_client, &sv.edicts, &sv.num_edicts, &pr_edict_size, sv.model_precache,
	sv_playermodel, &sv_magicmissmodel, &sv_ravenmodel, &sv_raven2model,
	&sv.time, &sv.next_PIV_time, &sv_globals.defLosses, &sv_globals.attLosses,
	&sv.datagram, &sv.reliable_datagram, &dmMode.integer, &sv_namedistance.value,
	sizeof (client_t), C(state), C(spectator), C(sendinfo), C(maxspeed), C(entgravity), C(edict), C(name), C(playerclass),
	C(datagram), C(send_message), C(old_frags), C(stats), C(spec_track), C(chokecount), C(netchan),
	C(netchan.message), C(netchan.cleartime), C(PIV), C(LastPIV),
	V(origin), V(angles), V(effects), V(mins), V(maxs), V(hull), V(frags), V(weaponmodel), V(level), V(deadflag),
	V(fixangle), V(wpn_sound), V(targAng), V(targPitch), V(targDist), V(dmg_take), V(dmg_save), V(dmg_inflictor),
	MAX_MODELS, STAT_WEAPON, cs_connected, cs_spawned, EF_NODRAW, EF_MUZZLEFLASH, DM_SIEGE,
	svc_chokecount, svc_damage, svc_setangle, svc_targetupdate, svc_updatestat, svc_updatestatlong,
	svc_updatedminfo, svc_updatesiegelosses, svc_update_piv, svc_entgravity, svc_maxspeed,
	PRINT_HIGH, _PRINT_NORMAL
};
