/* quakedef.h -- common definitions for client and server.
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

#ifndef __QUAKEDEFS_H
#define __QUAKEDEFS_H

#define __STRINGIFY(x) #x
#define STRINGIFY(x) __STRINGIFY(x)

#define	HOT_VERSION_MAJ		1
#define	HOT_VERSION_MID		5
#define	HOT_VERSION_MIN		10
#define	HOT_VERSION_REL_DATE	"2026-08-10"
#define	HOT_VERSION_STR		STRINGIFY(HOT_VERSION_MAJ) "." STRINGIFY(HOT_VERSION_MID) "." STRINGIFY(HOT_VERSION_MIN)
#define	GLQUAKE_VERSION		1.00
#define	ENGINE_VERSION		0.29
#define	ENGINE_NAME		"HexenWorld"

#include "game_defs.h"

#define	MAX_MSGLEN	7500		// max length of a reliable message
#define	MAX_DATAGRAM	1400		// max length of unreliable message

//
// per-level limits
//
#define	MAX_EDICTS	768		// FIXME: ouch! ouch! ouch!
#define	MAX_LIGHTSTYLES	64

#define	MAX_MODELS	512		/* Sent over the net as a word */
#define	MAX_SOUNDS	256		/* Sent over the net as a byte */

/* HexenWorld stat slots. */
#define	STAT_HEALTH		0
#define	STAT_AMMO		3
#define	STAT_SHELLS		6
#define	STAT_NAILS		7
#define	STAT_ROCKETS		8
#define	STAT_CELLS		9
#define	STAT_ACTIVEWEAPON	10
#define	STAT_ITEMS		15

/* These artifact flags use different bits in Hexen II. */
#define	ARTFLAG_FROZEN			(1 << 4)
#define	ARTFLAG_STONED			(1 << 5)
#define	ARTFLAG_DIVINE_INTERVENTION	(1 << 6)
#define	ARTFLAG_BOOTS			(1 << 7)	/* ART_CLIMB in siege gamecode	*/

//
// Player Classes
//
#define MAX_PLAYER_CLASS	6	/* total number of available player classes			*/
#define CLASS_DWARF		6

//
// Siege teams
//
#define ST_DEFENDER		1
#define ST_ATTACKER		2

//
// Dm Modes
//
#define DM_CAPTURE_THE_TOKEN	1
#define DM_HUNTER		2
#define DM_SIEGE		3

//
// print flags
//
#define	PRINT_LOW		0	// pickup messages
#define	PRINT_MEDIUM		1	// death messages
#define	PRINT_HIGH		2	// critical messages
#define	PRINT_CHAT		3	// chat messages
#define	PRINT_SOUND		4	// says a sound


/* include our common header file	*/
/* FIXME: kill this in the future and make each C
   file include only the necessary headers.	*/
#if defined(SERVERONLY)
#include "qwsvinc.h"
#else
#include "quakeinc.h"
#endif

#endif	/* __QUAKEDEFS_H */
