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

struct EffectT
{
	int			type;
	float		expire_time;
	unsigned int	client_list;

	union
	{
		struct
		{
			vec3_t e_size, dir, min_org, max_org;
			float next_time, wait;
			int color, count;
		} Rain;
		struct
		{
			vec3_t pos, angle, movedir;
			vec3_t vforward, vup, vright;
			int color, cnt;
		} Fountain;
		struct
		{
			vec3_t origin;
			float radius;
		} Quake;
		struct
		{
			vec3_t origin;
			vec3_t velocity;
			int entity_index;
			float time_amount, framelength, frame;
			int entity_index2;  /* second is only used for telesmk1 */
		} Smoke;
		struct
		{
			vec3_t origin;
			vec3_t velocity;
			int ent1, owner;
			int state, material, tag;
			float time_amount, height, sound_time;
		} Chain;
		struct
		{
			vec3_t origin;
			int entity_index;
			float time_amount;
			int reverse;	/* Forward animation has been
					   run, now go backwards */
		} Flash;
		struct
		{
			vec3_t origin;
			int entity_index[13];
			float time_amount;
			int stage;
		} RD; /* Rider Death */
		struct
		{
			int entity_index[16];
			vec3_t origin;
			vec3_t velocity[16];
			float time_amount, framelength;
			float skinnum;
		} Teleporter;
		struct
		{
			vec3_t angle;
			vec3_t origin;
			vec3_t avelocity;
			vec3_t velocity;
			int entity_index;
			float time_amount;
			float speed;
		} Missile;
		struct
		{
			vec3_t angle;	/* as per missile */
			vec3_t origin;
			vec3_t avelocity;
			vec3_t velocity;
			int entity_index;
			float time_amount;
			float	scale;	/* star effects on top of missile */
			int	scaleDir;
			int	ent1, ent2;
		} Star;
		struct
		{
			vec3_t origin[6];
			vec3_t velocity;
			vec3_t angle;
			vec3_t vel[5];
			int ent[5];
			float gonetime[5];/* when a bolt isn't active, check here
					  to see where in the gone process it is?
					  not sure if that's the best way to handle
					  it. */
			int state[5];
			int activebolts, turnedbolts;
			int bolts;
			float time_amount;
			int randseed;
		} Xbow;
		struct
		{
			vec3_t offset;
			int owner;
			int count;
			float time_amount;
		} Bubble;
	} ef;
};

#endif	/* __EFFECTS_H */
