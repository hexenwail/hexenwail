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

struct EffectT
{
	int			type;
	float		expire_time;

	union
	{
		struct
		{
			vec3_t e_size, dir, min_org, max_org;
			float next_time, wait;
			int color, count, veer, flags;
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
		} Smoke;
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
			int color;
			float lifetime;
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
			vec3_t origin;
			vec3_t velocity;
			int ent1, owner;
			int state, material, tag;
			float time_amount, height;
		} Chain;
		struct
		{
			vec3_t angle, origin, avelocity, velocity;
			int entity_index, ent1, ent2;
			float time_amount, scale;
			int scale_dir;
		} Star;
		struct
		{
			vec3_t origin[5];
			vec3_t velocity, angle, vel[5];
			int ent[5], state[5];
			float gonetime[5], time_amount;
			int activebolts, turnedbolts, bolts, randseed;
		} Xbow;
		struct
		{
			vec3_t offset;
			int owner, count;
			float time_amount;
		} Bubble;
		struct
		{
			int	entity_index[16];
			vec3_t	velocity[16];
			vec3_t	avel[3];
			vec3_t	origin;
			unsigned char type;
			vec3_t	srcVel;
			unsigned char numChunks;
			float	time_amount;
			float	aveScale;
		} Chunk;

	} ef;
};

#endif	/* __EFFECTS_H */
