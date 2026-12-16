/* screen.h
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

#ifndef __HX2_SCREEN_H
#define __HX2_SCREEN_H

#define PLAQUE_WIDTH	26	/* width for the info plaques */

void SCR_Init (void);
void SCR_UpdateScreen (void);
void SCR_UpdateWholeScreen (void);
/* tan(zoomed fov/2) / tan(fov/2): 1 unless +zoom narrows the view.  Mouse
 * and gyro turning scale by it, as Ironwail's IN_FovScale.  #766 */
float SCR_ZoomFovScale (void);

void SCR_CenterPrint (const char *str);
void SCR_CenterPrintNoLog (const char *str);	/* shown, never echoed to the console */
//void SCR_BringDownConsole (void);

void SCR_BeginLoadingPlaque (void);
void SCR_EndLoadingPlaque (void);

void SCR_DrawLoading (void);	// for the Loading plaque
// The stage line under the plaque.  SCR_LoadingTick redraws it from inside
// a blocking loop; both are no-ops when the plaque is down.  GitHub #571.
void SCR_SetLoadingStatus (const char *fmt, ...) FUNC_PRINTF(1,2);
void SCR_SetLoadingRetry (const char *fmt, ...) FUNC_PRINTF(1,2);	// text only, not progress
void SCR_LoadingTick (void);

void SCR_SetPlaqueMessage (const char *msg);	// set pointer to current plaque message
int SCR_ModalMessage (const char *text, float timeout);
// y/n prompt.  timeout is in seconds; 0 waits forever, which is what every
// caller but vid_test wants.  A timed-out prompt answers no.  uhexen2-x5e6
//
// This waits for the keypress by blocking, so it only works where the target
// can deliver one while the engine is inside a frame.  Where it cannot -- a
// browser delivers key events only between frames, and the wait spins inside a
// single wasm frame -- this answers no at once rather than hanging.
//
// Menu code should not use this at all.  The menus draw their confirmations as
// a menu state (see M_Confirm in menu.c), which works on every target instead
// of being a platform special case.

#ifndef H2W
extern	int			total_loading_size;	// global vars for
extern	int			current_loading_size;	// the Loading screen
extern	int			entity_file_size, loading_stage;
#endif

extern	float		scr_con_current;
extern	float		scr_conlines;		// lines of console to display

extern	int			scr_fullupdate;	// set to 0 to force full redraw
extern	int			scr_topupdate;	// set to 0 to force top redraw
extern	int			sb_lines;

extern	int			clearnotify;	// set to 0 whenever notify text is drawn
extern	qboolean	scr_disabled_for_loading;
extern	qboolean	scr_skipupdate;
extern	qboolean	block_drawing;

extern	cvar_t		scr_fov;
extern	cvar_t		scr_fov_adapt;
extern	cvar_t		scr_viewsize;
extern	cvar_t		scr_demobar_timeout;
extern	cvar_t		scr_contrans;
extern	cvar_t		scr_centerprintbg;
extern	cvar_t		scr_menubgstyle;
extern	cvar_t		scr_menubgalpha;
extern	int		trans_level;

// only the refresh window will be updated unless these variables are flagged 
extern	int			scr_copytop;
extern	int			scr_copyeverything;

#endif	/* __HX2_SCREEN_H */

