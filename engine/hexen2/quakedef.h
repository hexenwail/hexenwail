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

/* Hexenwail fork — based on Hammer of Thyrion 1.5.10, Hexen II engine 1.29 */
#define	HW_BASE_VERSION		"0.8.1.12"

/* Numeric form of HW_BASE_VERSION, for the read-only `hexenwail' cvar that
 * lets a HexenC mod ask which engine it is running under (issue #279).
 *
 * A mod cannot read a string cvar usefully -- builtin #45 cvar() returns a
 * float -- and it cannot use checkextension() portably either, because that
 * builtin is #130 here and #99 in DP/FTE (see PF_checkextension).  cvar() is
 * #45 in every Hexen II engine including FTE's Hexen II support, so a number
 * is the only probe that compiles and runs the same everywhere:
 *
 *	float(string s) cvar = #45;
 *	if (cvar("hexenwail") >= 80031) { ... }
 *
 * It returns 0 on every engine that is not this one, because an unknown cvar
 * reads as 0 -- that is the whole detection mechanism, so the name must never
 * be reused for anything else.
 *
 * MAJOR*1000000 + MINOR*10000 + PATCH*100 + REV, so it increases across every
 * component and a plain >= works: 0.8.0-beta.r31 is 80031, 0.9.0-beta.r1 is
 * 90001, 1.0.0 is 1000000.  Beta/alpha phase is deliberately not encoded --
 * it would have to sort somewhere, and no mod should branch on it.
 *
 * These four MUST track HW_BASE_VERSION.  The version-bump skill edits the
 * string, and a bump that forgets these numbers is the obvious failure mode,
 * so engine/tests/version_cvar_test.c parses the string out of this header and
 * fails the build if they disagree.  Update both, or the gate stops you. */
#define	HW_VERSION_MAJOR	0
#define	HW_VERSION_MINOR	8
#define	HW_VERSION_PATCH	1
#define	HW_VERSION_REV		12
#define	HW_VERSION_NUM		(HW_VERSION_MAJOR * 1000000 +	\
				 HW_VERSION_MINOR * 10000 +	\
				 HW_VERSION_PATCH * 100 +	\
				 HW_VERSION_REV)
#ifdef HW_GIT_VERSION
#define	HW_VERSION		HW_GIT_VERSION
#else
#define	HW_VERSION		HW_BASE_VERSION
#endif
#define	GLQUAKE_VERSION		1.00
#define	ENGINE_VERSION		1.29
#define	ENGINE_NAME		"Hexenwail"

#define	MAX_QPATH	64	// max length of a quake game pathname

#define	QUAKE_GAME		// as opposed to utilities

// !!! if this is changed, it must be changed in d_ifacea.h too !!!
#define CACHE_SIZE	32	// used to align key data structures

#define Q_UNUSED(x)	(x = x)	// for pesky compiler / lint warnings

#define	MINIMUM_MEMORY	0x550000
#define	MINIMUM_MEMORY_LEVELPAK	(MINIMUM_MEMORY + 0x100000)

#define MAX_NUM_ARGVS	50

// up / down
#define	PITCH		0

// left / right
#define	YAW		1

// fall over
#define	ROLL		2

//
// Timing macros
//
#define HX_FRAME_TIME	0.05
#define HX_FPS		20

//#ifdef DEMOBUILD
//#define	MAX_CLIENTS	8
//#endif
#define	MAX_CLIENTS	16

#define	ON_EPSILON	0.1		// point on plane side epsilon

#define	DIST_EPSILON	(0.03125)	// 1/32 epsilon to keep floating point happy (moved from world.h)

#define	MAX_MSGLEN	32768		// max length of a reliable message
#define	MAX_DATAGRAM	4096		// max length of unreliable message

/* MAX_MSGLEN and MAX_DATAGRAM above size *our* buffers, i.e. the most this
 * engine can build or receive.  What we are allowed to SEND is a property of
 * the negotiated protocol.  Older peers may truncate oversized datagrams
 * or reassemble reliable fragments without checking their receive buffer.
 * Respect SV_MaxDatagram() and SV_MaxReliableMessage() even when the local
 * driver could carry more. */
#define	MAX_DATAGRAM_OLD	1024	/* protocols 18-20: upstream uHexen2 MAX_DATAGRAM	*/
#define	MAX_DATAGRAM_114	2048	/* protocol 21: Shanjaq's MAX_DATAGRAM_114		*/
#define	MAX_MSGLEN_OLD		16384	/* protocols 18-20: upstream uHexen2 NET_MAXMESSAGE	*/

#define MAX_PRINTMSG	4096		// maximum allowed print message length

//
// per-level limits
//
/* MIN_EDICTS/MAX_EDICTS bound the runtime `max_edicts` cvar (default 16384,
 * sv_main.c).  MAX_EDICTS is a compile-time ceiling because arrays are sized
 * by it: cl_entities and pimp_overrides in BSS (~11 MB and ~1.7 MB at 32000)
 * and SV_PushMove's moved_edict[]/moved_from[], static rather than stack for
 * exactly this reason (~0.6 MB per routine).  The edicts themselves are hunk
 * memory sized by the latched cvar, ~1.5 KB each.  Raised 8192 -> 32000 in
 * GitHub #411; what the wire can carry past 8192 is in SV_SoundEntityFits. */
#define	MIN_EDICTS	256
#define	MAX_EDICTS	32000	/* Ironwail's ceiling; max_edicts defaults to 16384 (GitHub #411) */
#define	MAX_LIGHTSTYLES	256

#define	MAX_MODELS	2048		/* Sent over the net as a word */
#define	MAX_SOUNDS_OLD	256		/* Hexen2 v1.11 (protocol 18) and older: sent as a byte	*/
#define	MAX_SOUNDS_H2MP	512		/* Mission Pack (protocol 19), messy thing:		*/
					/* SV_StartSound sends it as a byte, but PF_ambientsound
					   sends it as a word.					*/
#define	MAX_SOUNDS_UH2	1024		/* protocol 21 (PROTOCOL_UH2_114).  svc_sound still	*/
					/* sends the index as a byte, but SND_OVERFLOW (+256)
					   and SND_OVERFLOW2 (+512) may now both be set, so the
					   wire tops out at 255+256+512 == 1023.  1024 is the
					   ceiling the encoding gives us, not a chosen number:
					   going higher needs a wider field in svc_sound.	*/
#define	MAX_SOUNDS	(MAX_SOUNDS_UH2)

					/* The array bound above is what the engine allocates.
					   What a given session may actually _use_ depends on
					   the negotiated protocol -- see SV_MaxSounds().	*/

#include "game_defs.h"

/* Hexen II stat slots and extended inventory. */
#define	STAT_FRAGS		1
#define	STAT_WEAPONFRAME	5

#define	MAX_INVENTORY_EX	32	/* Max extended inventory array size */
#define MAX_INVENTORY_EX_PAGES	8
#define MAX_ITEMS_EX		MAX_INVENTORY_EX * MAX_INVENTORY_EX_PAGES /* Max item definitions, thus / 8 = max pages */

/* These artifact flags use different bits in HexenWorld. */
#define	ARTFLAG_FROZEN			(1 << 7)
#define	ARTFLAG_STONED			(1 << 8)
#define	ARTFLAG_DIVINE_INTERVENTION	(1 << 9)

#define DRF_ANIMATEONCE			256

//
// Player Classes
//
#define MAX_PLAYER_CLASS	5	/* total number of available player classes			*/
#define PORTALS_EXTRA_CLASSES	1	/* number of player classes only available in the mission pack	*/

//#define BASE_ENT_ON		1
//#define BASE_ENT_SENT	2


/* include our common header file	*/
/* FIXME: kill this in the future and make each C
   file include only the necessary headers.	*/
#include "quakeinc.h"

#endif	/* __QUAKEDEFS_H */
