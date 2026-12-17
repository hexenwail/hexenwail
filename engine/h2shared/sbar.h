/*
 * sbar.h -- HUD / status bar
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

#ifndef __HX2_SBAR_H
#define __HX2_SBAR_H

// HEADER FILES ------------------------------------------------------------

// MACROS ------------------------------------------------------------------

// TYPES -------------------------------------------------------------------

// PUBLIC FUNCTION PROTOTYPES ----------------------------------------------

void Sbar_Init(void);
void Sbar_Changed(void);
int  Sbar_Draw(void);	// occupied height in status-bar canvas units, not viewport sb_lines
void SB_InvChanged(void);
void SB_InvReset(void);
int  SB_GetSelectedArtifact(void);	// artifact id to store in a savegame, -1 if none
void SB_SetSelectedArtifact(int artifact);	// seed it back from a loaded savegame
void SB_ViewSizeChanged(void);
void Sbar_DeathmatchOverlay(void);

// PUBLIC DATA DECLARATIONS ------------------------------------------------

extern int sb_lines; // scan lines to draw

extern cvar_t sbtrans;	// statusbar transparency: 0 opaque, 1 light, 2 heavy (software renderer)
extern cvar_t scr_sbaralpha;	// bottom bar opacity, GL renderer (GitHub #83)


#endif	/* __HX2_SBAR_H */

