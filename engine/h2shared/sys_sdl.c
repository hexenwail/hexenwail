/* sys_sdl.c -- client callbacks for engine/rust/src/platform_web.rs
 *
 * Run input, console output, allocations and Host_Frame on the C side of
 * the recovery boundary. The SDL clock and scheduling policy live in Rust.
 *
 * Copyright (C) 2008-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "sdl_inc.h"
#ifdef __EMSCRIPTEN__
/* Sys_MainLoop hands the frame to requestAnimationFrame.  Included here
 * rather than relied on transitively: the software-renderer web build never
 * pulls in glheader.h, which is where this used to arrive from. */
#include <emscripten/emscripten.h>
#endif

#include <time.h>
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
#include "sys_launcherenv.h"
#endif

extern int Sys_SDLStart (const char *version);
extern void Sys_SDLVersion (int *major, int *minor, int *micro);
extern int Sys_ClipboardText (char **text, int capacity);
extern double Sys_PaceFrame (double previous, double *now, int browser, int dedicated,
		float ticrate, float max_fps, int focused, int hidden, qboolean *skip_update);

void Sys_SendKeyEvents (void)
{
	IN_SendKeyEvents();
}

/*
================
Sys_OpenURL

SDL_OpenURL, with the player's own environment for whatever it spawns:
xdg-open and the browser are host programs, and the nix launcher's GL
overrides (scripts/nix-gl-env.sh) would hand them a Mesa built for our glibc.
SDL forks from this thread and the child takes the environment as it is at
that moment, so the player's values are put back for the length of the call.
sys_launcherenv.h has the protocol; without the launcher this is SDL_OpenURL.
================
*/
void Sys_OpenURL (const char *url)
{
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
	launcherenv_t	env;

	LauncherEnv_Restore (&env);
#endif
	if (!SDL_OpenURL (url))
		Con_Printf ("Could not open %s: %s\n", url, SDL_GetError ());
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
	LauncherEnv_Reapply (&env);
#endif
}

/* The console takes a zone allocation, not SDL's clipboard allocation. */
char *Sys_GetClipboardData (void)
{
	char *data = NULL;
	char *cliptext;

	int size = Sys_ClipboardText (&cliptext, MAXCMDLINE);
	if (size)
	{
		data = (char *) Z_Malloc(size, Z_MAINZONE);
		q_strlcpy (data, cliptext, size);
	}
	SDL_free(cliptext);
	return data;
}

/* time_t and struct tm are platform-specific, notably on MinGW. */
void Sys_LocalTimeString (char *buf, size_t size, const char *format)
{
	time_t t = time (NULL);
	strftime (buf, size, format, localtime (&t));
}

void Sys_CheckSDL (void)
{
	int major, minor, micro;
	Sys_SDLVersion (&major, &minor, &micro);
	if (isDedicated)
		Sys_Printf ("SDL: %i.%i.%i\n", major, minor, micro);
	else
		Con_Diagf (SYS, "SDL: %i.%i.%i\n", major, minor, micro);
}

void Sys_SDLInit (void)
{
	if (!Sys_SDLStart (HW_BASE_VERSION))
		Sys_Error("SDL failed to initialize: %s", SDL_GetError());
}

#ifdef __EMSCRIPTEN__
#define SDL_BROWSER 1
#else
#define SDL_BROWSER 0
#endif

static double	mainloop_oldtime;

static void Sys_MainFrame (void)
{
	double time, newtime;
	qboolean dedicated = isDedicated;
	qboolean focused = false, minimized = false;

	if (!dedicated)
	{
		Sys_SendKeyEvents ();
		focused = VID_HasMouseOrInputFocus ();
		minimized = VID_IsMinimized ();
	}
	time = Sys_PaceFrame (mainloop_oldtime, &newtime, SDL_BROWSER, dedicated,
			sys_ticrate.value, host_maxfps.value, focused,
			minimized || block_drawing, &scr_skipupdate);
	Host_Frame (time);
	mainloop_oldtime = newtime;
}

void Sys_MainLoop (void)
{
	mainloop_oldtime = Sys_DoubleTime ();

#ifdef __EMSCRIPTEN__
	/* Emscripten: use requestAnimationFrame (fps=0), simulate infinite loop */
	emscripten_set_main_loop(Sys_MainFrame, 0, 1);
#else
	while (1)
		Sys_MainFrame();
#endif
}
