/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gl_vidsdl.c -- SDL GL vid component
 * Select window size and mode and init SDL in GL mode.
 *
 * Changed 7/11/04 by S.A.
 * - Fixed fullscreen opengl mode, window sizes
 * - Options are now: -fullscreen, -height, -width, -bpp
 * - The "-mode" option has been removed
 *
 * Changed 7/01/06 by O.S
 * - Added video modes enumeration via SDL
 * - Added video mode changing on the fly.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016  O.Sezer <sezero@users.sourceforge.net>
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

static void Boot (void)
{
	int i;
	// init sdl
	// the first check is actually unnecessary
	if ((SDL_WasInit(SDL_INIT_VIDEO)) == 0)
	{
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
			Sys_Error ("Couldn't init video: %s", SDL_GetError());
	}

#ifdef GL_DLSYM
	i = COM_CheckParm("--gllibrary");
	if (i == 0)
		i = COM_CheckParm ("-gllibrary");
	if (i == 0)
		i = COM_CheckParm ("-g");
	if (i && i < com_argc - 1)
		gl_library = com_argv[i+1];
	else
		gl_library = NULL;	// trust SDL's wisdom here

	// load the opengl library -- under -gpu only if SDL_GPU fails (VID_SetMode)
#ifdef USE_SDL_GPU
	if (!vid_gpu_try)
#endif
	if (!GL_OpenLibrary(gl_library))
	{
		/* A library the user named must load.  SDL's own default need not
		 * load this early: SDL_CreateWindow(SDL_WINDOW_OPENGL) loads it
		 * again, and on some setups that later load is the one that works.
		 * Until r34 this branch never ran -- the result was tested the
		 * SDL2 way (== -1), so every failure read as success -- and a
		 * failure here on such a setup cost nothing.  Making it fatal
		 * stopped those setups from starting ("Could not get EGL display"
		 * under Wayland).  So say what failed and carry on: if the window
		 * cannot get GL either, VID_SetMode reports that, with SDL's
		 * error, as it always did. */
		if (gl_library != NULL)
			Sys_Error ("Unable to load GL library %s", gl_library);
		Con_SafePrintf ("SDL could not load the GL library ahead of the window (%s); "
				"it tries again when the window is created\n", SDL_GetError());
	}
#endif
	//set the mode
	VID_SetMode (vid_mode.integer);
	ClearAllStates ();

	GL_SetupLightmapFmt();
	GL_Init ();
	VID_InitGamma();
	VID_InitMouseCursors();
}
