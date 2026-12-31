/*
 * sv_globals.h -- live Hexen II and HexenWorld VM bindings.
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

#ifndef H2_SV_GLOBALS_H
#define H2_SV_GLOBALS_H

/* Pointers into the loaded program, not its version-specific globals image. */
typedef struct
{
	int	*self;		/* @ offset 28. */
	int	*other;
	int	*world;
	float	*time;
	float	*frametime;
#ifdef H2W
	int	*newmis;
#endif
	float	*force_retouch;
	string_t	*mapname;
	string_t	*startspot;
	float	*deathmatch;
	float	*randomclass;	/* Hexen II: since v1.09 */
#ifdef H2W
	float	*damageScale;
	float	*meleeDamScale;
	float	*shyRespawn;
	float	*spartanPrint;
	float	*manaScale;
	float	*tomeMode;
	float	*tomeRespawn;
	float	*w2Respawn;
	float	*altRespawn;
	float	*fixedLevel;
	float	*autoItems;
	float	*dmMode;
	float	*easyFourth;
	float	*patternRunner;
#endif
	float	*coop;
	float	*teamplay;
#ifndef H2W
	float	*cl_playerclass;	/* only in v1.12 */
#endif
	float	*serverflags;
	float	*total_secrets;
	float	*total_monsters;
	float	*found_secrets;
	float	*killed_monsters;
	float	*chunk_cnt;
	float	*done_precache;
	/* parm1-16 form an array.  Unlike Quake, Hexen II progs has them
	 * in order parms1..2 parms4..16 as float and parm3 as string_t */
	float	*parm;
	vec3_t	*v_forward;
	vec3_t	*v_up;
	vec3_t	*v_right;
	float	*trace_allsolid;
	float	*trace_startsolid;
	float	*trace_fraction;
	vec3_t	*trace_endpos;
	vec3_t	*trace_plane_normal;
	float	*trace_plane_dist;
	int	*trace_ent;
	float	*trace_inopen;
	float	*trace_inwater;
	int	*msg_entity;
	float	*cycle_wrapped;
	float	*crouch_cnt;
	/* Hexen II v1.12 omits modelindex_assassin through modelindex_necromancer. */
	float	*modelindex_assassin;
	float	*modelindex_crusader;
	float	*modelindex_paladin;
	float	*modelindex_necromancer;
	float	*modelindex_sheep;
	float	*num_players;
	float	*exp_mult;
#ifdef H2W
	/* max_players in v0.12 and newer.
	 * Was above exp_mult in v0.12 ! */
	float	*max_players;
	/* defLosses and attLosses are
	 * for Siege:  v0.14 and newer.  */
	float	*defLosses;
	float	*attLosses;
#endif
	/* functions */
	func_t	*main;
	func_t	*StartFrame;
	func_t	*PlayerPreThink;
	func_t	*PlayerPostThink;
	func_t	*ClientKill;
	func_t	*ClientConnect;
	func_t	*PutClientInServer;
	func_t	*ClientReEnter;
	func_t	*ClientDisconnect;
	func_t	*ClassChangeWeapon;
#ifdef H2W
	func_t	*SetNewParms;
	func_t	*SetChangeParms;
	func_t	*SmitePlayer;
#endif
} sv_globals_t;

#endif /* H2_SV_GLOBALS_H */
