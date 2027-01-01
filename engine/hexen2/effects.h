/* effects.h -- effect types and defs for Hexen II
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

#ifndef __EFFECTS_H
#define __EFFECTS_H

#include "effect_ids.h"

/* New for Mission Pack... */
#define CE_FLAMESTREAM		42	/* Flamethrower */
#define CE_SNOW			43
#define CE_GRAVITYWELL		44
#define CE_BLDRN_EXPL		45
#define CE_ACID_MUZZFL		46
#define CE_ACID_HIT		47
#define CE_FIREWALL_SMALL	48
#define CE_FIREWALL_MEDIUM	49
#define CE_FIREWALL_LARGE	50
#define CE_LBALL_EXPL		51
#define CE_ACID_SPLAT		52
#define CE_ACID_EXPL		53
#define CE_FBOOM		54
#define CE_CHUNK		55
#define CE_BOMB			56
#define CE_BRN_BOUNCE		57
#define CE_LSHOCK		58
#define CE_FLAMEWALL		59
#define CE_FLAMEWALL2		60
#define CE_FLOOR_EXPLOSION3	61
#define CE_ONFIRE		62

/* Collision-free client-only types for HexenWorld's incompatible CE table. */
#define CE_HW_MISSILESTAR	63
#define CE_HW_EIDOLONSTAR	64
#define CE_HW_SHEEPINATOR	65
#define CE_HW_TRIPMINE		66
#define CE_HW_BONEBALL		67
#define CE_HW_RAVENSTAFF	68
#define CE_HW_TRIPMINESTILL	69
#define CE_HW_SCARABCHAIN	70
#define CE_HW_XBOWSHOOT		71
#define CE_HW_RAVENPOWER	72
#define CE_HW_DRILLA		73
#define CE_HW_DEATHBUBBLES	74
#define CE_HW_RIPPLE		75

#include "effect_types.h"

#endif	/* __EFFECTS_H */
