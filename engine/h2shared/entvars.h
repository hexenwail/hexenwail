/*
 * entvars.h -- HCC entity fields for Hexen II and HexenWorld.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2005-2026  O.Sezer <sezero@users.sourceforge.net>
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

#ifndef H2_ENTVARS_H
#define H2_ENTVARS_H

/* Field order is part of the VM ABI. Integrated clients use the Hexen II
 * layout; only the HexenWorld server needs the additional fields. */
typedef struct
{
	float	modelindex;
	vec3_t	absmin;
	vec3_t	absmax;
	float	ltime;
#ifdef H2W
	float	lastruntime;
#endif
	float	movetype;
	float	solid;
	vec3_t	origin;
	vec3_t	oldorigin;
	vec3_t	velocity;
	vec3_t	angles;
	vec3_t	avelocity;
	vec3_t	punchangle;
	string_t	classname;
	string_t	model;
	float	frame;
	float	skin;
	float	effects;
	float	scale;
	float	drawflags;
	float	abslight;
	vec3_t	mins;
	vec3_t	maxs;
	vec3_t	size;
	float	hull;
	func_t	touch;
	func_t	use;
	func_t	think;
	func_t	blocked;
	float	nextthink;
	int	groundentity;
	float	stats_restored;
	float	frags;
	float	weapon;
	string_t	weaponmodel;
	float	weaponframe;
	float	health;
	float	max_health;
	float	playerclass;
#ifdef H2W
	float	next_playerclass;
	float	has_portals;	/* has_portals is NOT in v0.09 */
#endif
	float	bluemana;
	float	greenmana;
	float	max_mana;
	float	armor_amulet;
	float	armor_bracer;
	float	armor_breastplate;
	float	armor_helmet;
	float	level;
	float	intelligence;
	float	wisdom;
	float	dexterity;
	float	strength;
	float	experience;
	float	ring_flight;
	float	ring_water;
	float	ring_turning;
	float	ring_regeneration;
	float	haste_time;
	float	tome_time;
	string_t	puzzle_inv1;
	string_t	puzzle_inv2;
	string_t	puzzle_inv3;
	string_t	puzzle_inv4;
	string_t	puzzle_inv5;
	string_t	puzzle_inv6;
	string_t	puzzle_inv7;
	string_t	puzzle_inv8;
	float	experience_value;
	float	items;
	float	takedamage;
	int	chain;
	float	deadflag;
	vec3_t	view_ofs;
	float	button0;
	float	button1;
	float	button2;
	float	impulse;
	float	fixangle;
	vec3_t	v_angle;
	float	idealpitch;
	float	idealroll;
	float	hoverz;
	string_t	netname;
	int	enemy;
	float	flags;
	float	flags2;
	float	artifact_flags;
	float	colormap;
	float	team;
	float	light_level;
#ifdef H2W
	float	wpn_sound;
	float	targAng;
	float	targPitch;
	float	targDist;
#endif
	float	teleport_time;
	float	armortype;
	float	armorvalue;
	float	waterlevel;
	float	watertype;
	float	friction;
	float	ideal_yaw;
	float	yaw_speed;
	int	goalentity;
	float	spawnflags;
	string_t	target;
	string_t	targetname;
	float	dmg_take;
	float	dmg_save;
	int	dmg_inflictor;
	int	owner;
	vec3_t	movedir;
	float	message;
	float	soundtype;
	string_t	noise;
	string_t	noise1;
	string_t	noise2;
	string_t	noise3;
	float	rings;
	float	rings_active;
	float	rings_low;
	float	artifacts;
	float	artifact_active;
	float	artifact_low;
	float	hasted;
	float	inventory;
	float	cnt_torch;
	float	cnt_h_boost;
	float	cnt_sh_boost;
	float	cnt_mana_boost;
	float	cnt_teleport;
	float	cnt_tome;
	float	cnt_summon;
	float	cnt_invisibility;
	float	cnt_glyph;
	float	cnt_haste;
	float	cnt_blast;
	float	cnt_polymorph;
	float	cnt_flight;
	float	cnt_cubeofforce;
	float	cnt_invincibility;
	int	cameramode;
	int	movechain;
	func_t	chainmoved;
	float	string_index;
#ifdef H2W
	float	gravity;	/* gravity is not in v0.09 */
	float	siege_team;	/* siege support, in v0.12 and newer */
#endif
} entvars_t;

#endif /* H2_ENTVARS_H */
