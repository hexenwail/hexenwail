/*
 * sv_user.c -- server code for moving users
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"

edict_t	*sv_player = NULL;

extern	cvar_t	sv_friction;
cvar_t	sv_edgefriction = {"edgefriction", "2", CVAR_NONE};
cvar_t	sv_altnoclip = {"sv_altnoclip", "1", CVAR_ARCHIVE};
extern	cvar_t	sv_stopspeed;

cvar_t	sv_maxspeed = {"sv_maxspeed", "640", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	sv_accelerate = {"sv_accelerate", "10", CVAR_NONE};

cvar_t	sv_idealpitchscale = {"sv_idealpitchscale", "0.8", CVAR_NONE};
cvar_t	sv_idealrollscale = {"sv_idealrollscale", "0.8", CVAR_NONE};

#if defined(SERVERONLY)
static	cvar_t	cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
static	cvar_t	cl_rollangle = {"cl_rollangle", "2.0", CVAR_NONE};
#else
extern	cvar_t	cl_rollspeed;
extern	cvar_t	cl_rollangle;
#endif


/* Target layout and live settings for engine/rust/src/sv_user_h2.rs.
 * Dedicated roll cvars stay local; a listen server shares view.c's. */
#define V(field) offsetof (edict_t, v.field)
const struct {
	size_t flags, movetype, angles, origin, view_ofs, hull, idealpitch;
	size_t velocity, mins, friction, punchangle, v_angle, health, fixangle;
	size_t teleport_time, waterlevel, movedir, playerclass, level;
	size_t forwardmove, sidemove, upmove;
	const double *time;
	const float *pitchscale, *rollspeed, *rollangle, *maxspeed, *accelerate;
	const float *friction_value, *edgefriction, *stopspeed;
	const int *altnoclip;
	int onground, waterjump, walk, fly, noclip, none, paladin, demon, aot_friction;
} SvUserH2_TargetFacts = {
	V(flags), V(movetype), V(angles), V(origin), V(view_ofs), V(hull), V(idealpitch),
	V(velocity), V(mins), V(friction), V(punchangle), V(v_angle), V(health), V(fixangle),
	V(teleport_time), V(waterlevel), V(movedir), V(playerclass), V(level),
	offsetof (client_t, cmd.forwardmove), offsetof (client_t, cmd.sidemove),
	offsetof (client_t, cmd.upmove),
	&sv.time, &sv_idealpitchscale.value, &cl_rollspeed.value, &cl_rollangle.value,
	&sv_maxspeed.value, &sv_accelerate.value, &sv_friction.value, &sv_edgefriction.value,
	&sv_stopspeed.value, &sv_altnoclip.integer,
	FL_ONGROUND, FL_WATERJUMP, MOVETYPE_WALK, MOVETYPE_FLY, MOVETYPE_NOCLIP,
	MOVETYPE_NONE, CLASS_PALADIN, CLASS_DEMON, USE_AOT_FRICTION
};
#undef V

int SvUserH2_V112 (void)
{
	return progs->crc == PROGS_V112_CRC;
}

float SvUserH2_Trace (vec3_t start, vec3_t end, int *allsolid)
{
	trace_t tr = SV_Move (start, vec3_origin, vec3_origin, end, 1, sv_player);
	*allsolid = tr.allsolid;
	return tr.fraction;
}

#if !defined(SERVERONLY)
void SvUserH2_ResetDrift (void)
{
	cl.nodrift = false;
	cl.driftmove = 0;
}
#endif


/* sv_input_h2.rs borrows the live server state. Keep both the H2-specific
 * usercmd layout and the dedicated server's private roll cvars here. */
#define C(field) offsetof (client_t, field)
#define V(field) offsetof (edict_t, v.field)
const struct {
	client_t **clients;
	const int *maxclients;
	qboolean *js_protocol19;
	const qboolean *paused;
	const double *time;
	cvar_t *rollspeed, *rollangle;
	size_t client_size, cmd_size, active, spawned, connection, edict, name;
	size_t cmd, forwardmove, sidemove, upmove, ping_times, num_pings;
	size_t last_frame, last_sequence;
	size_t v_angle, button0, button2, flags2, impulse, light_level, inventory;
	int ping_count, crouched;
} SvInputH2_TargetFacts = {
	&svs.clients, &svs.maxclients, &svs.js_protocol19, &sv.paused, &sv.time,
	&cl_rollspeed, &cl_rollangle,
	sizeof (client_t), sizeof (usercmd_t), C(active), C(spawned), C(netconnection),
	C(edict), C(name), C(cmd), C(cmd.forwardmove), C(cmd.sidemove), C(cmd.upmove),
	C(ping_times), C(num_pings), C(last_frame), C(last_sequence),
	V(v_angle), V(button0), V(button2), V(flags2), V(impulse), V(light_level), V(inventory),
	NUM_PING_TIMES, FL2_CROUCHED
};
#undef V
#undef C
