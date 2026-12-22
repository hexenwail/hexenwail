/*
 * cdaudio.h -- client cd audio functions
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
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


#ifndef __CDAUDIO_H
#define __CDAUDIO_H

/* Missing CD hardware is routine unless the player chose a drive. */
#define CDAudio_ProbeFailed(...) do { \
	if (COM_CheckParm("-cddev")) \
		Con_Printf("WARNING: CD audio unavailable: " __VA_ARGS__); \
	else \
		Con_Diagf(SND, "CD audio: " __VA_ARGS__); \
} while (0)

int	CDAudio_Init (void);
int	CDAudio_Play (byte track, qboolean looping);
	/* returns 0 for success, -1 for failure. */
void	CDAudio_Stop (void);
void	CDAudio_Pause (void);
void	CDAudio_Resume (void);
void	CDAudio_Shutdown (void);
void	CDAudio_Update (void);

#endif	/* __CDAUDIO_H */

