/* effects.h -- effect types and defs for Hexen2World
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

#define THINGTYPE_DIRT		25

#define XBOW_IMPACT_DEFAULT	0
#define XBOW_IMPACT_GREENFLESH	2
#define XBOW_IMPACT_REDFLESH	4
#define XBOW_IMPACT_WOOD	6
#define XBOW_IMPACT_STONE	8
#define XBOW_IMPACT_METAL	10
#define XBOW_IMPACT_ICE		12
#define XBOW_IMPACT_MUMMY	14

/* New for HexenWorld... */
#define CE_HWMISSILESTAR	42
#define CE_HWEIDOLONSTAR	43
#define CE_HWSHEEPINATOR	44
#define CE_TRIPMINE		45
#define CE_HWBONEBALL		46
#define CE_HWRAVENSTAFF		47
#define CE_TRIPMINESTILL	48
#define CE_SCARABCHAIN		49
#define CE_SM_EXPLOSION2	50
#define CE_HWSPLITFLASH		51
#define CE_HWXBOWSHOOT		52
#define CE_HWRAVENPOWER		53
#define CE_HWDRILLA		54
#define CE_DEATHBUBBLES		55

/* New for Mission Pack... */
#define CE_RIPPLE		56
#define CE_BLDRN_EXPL		57
#define CE_ACID_MUZZFL		58
#define CE_ACID_HIT		59
#define CE_FIREWALL_SMALL	60
#define CE_FIREWALL_MEDIUM	61
#define CE_FIREWALL_LARGE	62
#define CE_LBALL_EXPL		63
#define CE_ACID_SPLAT		64
#define CE_ACID_EXPL		65
#define CE_FBOOM		66
#define CE_BOMB			67
#define CE_BRN_BOUNCE		68
#define CE_LSHOCK		69
#define CE_FLAMEWALL		70
#define CE_FLAMEWALL2		71
#define CE_FLOOR_EXPLOSION3	72
#define CE_ONFIRE		73
#define CE_FLAMESTREAM		74

#define H2W_EFFECT_LAYOUT
#include "effect_types.h"
#undef H2W_EFFECT_LAYOUT

#endif	/* __EFFECTS_H */
