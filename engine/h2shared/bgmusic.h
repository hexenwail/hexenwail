/* Background music handling for Hexen II: Hammer of Thyrion (uHexen2)
 * Handles streaming music as raw sound samples and runs the midi driver
 *
 * Copyright (C) 1999-2005 Id Software, Inc.
 * Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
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

#ifndef _BGMUSIC_H_
#define _BGMUSIC_H_

extern qboolean	bgmloop;
extern cvar_t	bgm_extmusic;

qboolean BGM_Init (void);
void BGM_Shutdown (void);
#ifndef _NO_SOUND
void BGM_PlayStartupMusic (void);
#endif

void BGM_RegisterMidiDRV (void *drv);

qboolean BGM_Play (const char *filename);
void BGM_Stop (void);
void BGM_Update (void);
void BGM_Pause (void);
void BGM_Resume (void);

/* Each returns whether something started playing. */
qboolean BGM_PlayCDtrack (byte track, qboolean looping);
qboolean BGM_PlayMIDIorMusic (const char *filename);

/* The map's music under the current Music Type (bgmtype, bgm_extmusic), with
 * the other kind -- named music or CD track -- as the fallback when the first
 * is missing.  Stops everything under Music Type None. */
void BGM_PlayMapMusic (const char *midi_name, byte cdtrack, qboolean looping);

#ifndef _NO_MIDIDRV
/* init and shutdown procedures for midi driver: */
qboolean MIDI_Init (void);
void MIDI_Cleanup (void);
#endif

#endif	/* _BGMUSIC_H_ */

