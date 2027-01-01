/* effect_types.h -- Hexen II and HexenWorld effect storage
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

/* Included and guarded by each protocol's effects.h. The HexenWorld
 * server has a distinct layout; the integrated client uses Hexen II's
 * layout even for translated HexenWorld effects. */
struct EffectT
{
	int			type;
	float		expire_time;
#ifdef H2W_EFFECT_LAYOUT
	unsigned int	client_list;
#endif

	union
	{
		struct
		{
			vec3_t e_size, dir, min_org, max_org;
			float next_time, wait;
#ifdef H2W_EFFECT_LAYOUT
			int color, count;
#else
			int color, count, veer, flags;
#endif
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
#ifdef H2W_EFFECT_LAYOUT
			int entity_index2;  /* second is only used for telesmk1 */
#endif
		} Smoke;
#ifdef H2W_EFFECT_LAYOUT
		struct
		{
			vec3_t origin;
			vec3_t velocity;
			int ent1, owner;
			int state, material, tag;
			float time_amount, height, sound_time;
		} Chain;
#endif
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
#ifndef H2W_EFFECT_LAYOUT
			int color;
			float lifetime;
#endif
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
#ifdef H2W_EFFECT_LAYOUT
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
#else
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
#endif
		struct
		{
			vec3_t offset;
#ifdef H2W_EFFECT_LAYOUT
			int owner;
			int count;
#else
			int owner, count;
#endif
			float time_amount;
		} Bubble;
#ifndef H2W_EFFECT_LAYOUT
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
#endif
	} ef;
};
