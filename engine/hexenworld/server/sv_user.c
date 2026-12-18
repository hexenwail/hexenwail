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

edict_t	*sv_player;

/* The client string commands, SV_ExecuteUserCommand, SV_ExecuteClientMessage
 * and SV_UserInit are engine/rust/src/sv_ucmd_hw.rs (#1151); the C originals
 * are frozen in engine/rust/sv_ucmd_hw/tests/original.c.  Command replay and
 * movement are engine/rust/src/sv_user_hw.rs.  The four cvars are extern for
 * engine/rust/sv_ucmd_hw_target.c. */

cvar_t	cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t	cl_rollangle = {"cl_rollangle", "2.0", CVAR_NONE};
cvar_t	sv_spectalk = {"sv_spectalk", "1", CVAR_NONE};
cvar_t	sv_allowtaunts = {"sv_allowtaunts", "1", CVAR_NONE};

//============================================================================

float *const SvUserHw_RollSpeed = &cl_rollspeed.value;
float *const SvUserHw_RollAngle = &cl_rollangle.value;

/*
====================
AddLinksToPmove

====================
*/
static void AddLinksToPmove (areanode_t *node, const vec3_t pmove_mins, const vec3_t pmove_maxs)
{
	link_t		*l, *next;
	edict_t		*check;
	int			pl;
	int			i;
	physent_t	*pe;

	pl = EDICT_TO_PROG(sv_player);

	// touch linked edicts
	for (l = node->solid_edicts.next ; l != &node->solid_edicts ; l = next)
	{
		next = l->next;
		check = EDICT_FROM_AREA(l);

		if (check->v.owner == pl)
			continue;		// player's own missile

		if (check->v.solid == SOLID_BSP
			|| check->v.solid == SOLID_BBOX
			|| check->v.solid == SOLID_SLIDEBOX)
		{
			if (check == sv_player)
				continue;

			for (i = 0; i < 3; i++)
			{
				if (check->v.absmin[i] > pmove_maxs[i]
						|| check->v.absmax[i] < pmove_mins[i])
					break;
			}

			if (i != 3)
				continue;

			if (pmove.numphysent == MAX_PHYSENTS)
				return;

			pe = &pmove.physents[pmove.numphysent];
			pmove.numphysent++;

			VectorCopy (check->v.origin, pe->origin);
			VectorCopy (check->v.angles, pe->angles);
			pe->info = NUM_FOR_EDICT(check);

			if (check->v.solid == SOLID_BSP)
				pe->model = sv.models[(int)(check->v.modelindex)];
			else
			{
				pe->model = NULL;
				VectorCopy (check->v.mins, pe->mins);
				VectorCopy (check->v.maxs, pe->maxs);
			}
		}
	}

	// recurse down both sides
	if (node->axis == -1)
		return;

	if ( pmove_maxs[node->axis] > node->dist )
		AddLinksToPmove (node->children[0], pmove_mins, pmove_maxs);
	if ( pmove_mins[node->axis] < node->dist )
		AddLinksToPmove (node->children[1], pmove_mins, pmove_maxs);
}

void SvUserHw_AddLinksToPmove (const vec3_t mins, const vec3_t maxs)
{
	AddLinksToPmove (sv_areanodes, mins, maxs);
}
