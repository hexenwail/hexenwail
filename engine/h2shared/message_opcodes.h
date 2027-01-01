/* message_opcodes.h -- shared Hexen II and HexenWorld message numbers and defaults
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

#ifndef H2_MESSAGE_OPCODES_H
#define H2_MESSAGE_OPCODES_H

/* Matching opcodes do not imply matching payload layouts. */

// Server to client
#define	svc_bad			0
#define	svc_nop			1
#define	svc_disconnect		2
#define	svc_updatestat		3	// [byte] index, then [long] H2 or [byte] HW
#define	svc_setview		5	// [short] entity number
#define	svc_sound		6	// <see code>
#define	svc_time		7	// [float] server time
#define	svc_print		8	// H2: [string]; HW: [byte] level [string]
#define	svc_stufftext		9	// [string] newline-terminated console commands
#define	svc_setangle		10	// [angle3] set the view angle to this absolute value
#define	svc_lightstyle		12	// [byte] [string]
#define	svc_updatefrags		14	// [byte] [short]
#define	svc_stopsound		16	// <see code>
#define	svc_particle		18	// [vec3] <variable>
#define	svc_damage		19
#define	svc_spawnstatic		20
#define	svc_spawnbaseline	22
#define	svc_temp_entity		23
#define	svc_centerprint		26	// [string] to put in center of the screen
#define	svc_killedmonster	27
#define	svc_foundsecret		28
#define	svc_spawnstaticsound	29	// sample width depends on protocol
#define	svc_intermission	30	// H2: [byte] index (none for Quake HUD); HW: origin and angles
#define	svc_finale		31	// [string] text; H2 accepts this only in Quake modes
#define	svc_cdtrack		32	// [byte] track; H2 also sends [byte] loop track
#define	svc_sellscreen		33

/* svc_sound defaults when the protocol-specific SND_* flags are absent. */
#define DEFAULT_SOUND_PACKET_VOLUME		255
#define DEFAULT_SOUND_PACKET_ATTENUATION	1.0

// Client to server
#define	clc_bad			0
#define	clc_nop 		1
#define	clc_move		3	// protocol-specific user command encoding
#define	clc_stringcmd		4	// [string] message

#endif /* H2_MESSAGE_OPCODES_H */
