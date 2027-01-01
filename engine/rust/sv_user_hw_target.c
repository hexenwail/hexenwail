/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * HexenWorld's client and edict layouts for sv_user_hw.rs. Offsets into
 * edicts include the engine fields preceding the QuakeC entvars.
 * Keep the addresses of the VM slots, not their map-specific bindings.
 */
#include "quakedef.h"

#define V(field) offsetof (edict_t, v.field)
#define CL(field) offsetof (client_t, field)

const struct {
	size_t spectator, lastcmd, oldbuttons, waterjumptime, maxspeed;
	size_t fixangle, v_angle, button0, button2, playerclass, flags2, impulse;
	size_t health, angles, velocity, origin, mins, hasted, movetype, hull;
	size_t teleport_time, gravity, waterlevel, watertype, flags, groundentity, touch;
	int class_dwarf, fl2_crouched, hull_crouch, fl_onground;
	int solid_bbox, solid_slidebox;
	double frame_time;
	func_t **player_pre_think, **player_post_think;
} SvUserHw_TargetFacts = {
	CL(spectator), CL(lastcmd), CL(oldbuttons), CL(waterjumptime), CL(maxspeed),
	V(fixangle), V(v_angle), V(button0), V(button2), V(playerclass), V(flags2), V(impulse),
	V(health), V(angles), V(velocity), V(origin), V(mins), V(hasted), V(movetype), V(hull),
	V(teleport_time), V(gravity), V(waterlevel), V(watertype), V(flags), V(groundentity), V(touch),
	CLASS_DWARF, FL2_CROUCHED, HULL_CROUCH, FL_ONGROUND,
	SOLID_BBOX, SOLID_SLIDEBOX, HX_FRAME_TIME,
	&sv_globals.PlayerPreThink, &sv_globals.PlayerPostThink
};

_Static_assert (MAX_EDICTS == 768, "update sv_user_hw.rs touch array");
